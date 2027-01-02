#include "pulls/forge.h"
#include "agent/claude_link.h"
#include "platform/files.h"
#include "platform/process.h"
#include "pulls/changes.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <format>
#include <iomanip>
#include <sstream>

namespace next {
namespace {

namespace fs = std::filesystem;

/// GitLab refuses a question that costs more than 250. Five projects cost about 140.
constexpr size_t kProjectsAtOnce = 5;
/// The question is an argument of a program, which Windows limits, and GitHub gives up a question that takes long.
constexpr size_t kRepositoriesAtOnce = 20;
/// Pages of 100 repositories to choose from, for each server.
constexpr int kMostPages = 5;
/// Part of the hourly limit of GitHub that is left for the person.
constexpr double kLeftForThePerson = 0.1;

constexpr const char* kGitHubFields = "number title url isDraft author{login} headRefName baseRefName headRefOid updatedAt mergeStateStatus commits(last:1){nodes{commit{statusCheckRollup{state}}}} viewerDidAuthor latestOpinionatedReviews(first:100,writersOnly:true){nodes{state}}";
constexpr const char* kGitLabFields = "iid title webUrl draft author{username} sourceBranch targetBranch diffHeadSha updatedAt detailedMergeStatus headPipeline{status}";

// ─── The programs ───────────────────────────────────────────────────────────

/// Asks the API of a server. The answer is null, with the reason, when it is not JSON.
Json Ask(const ForgePrograms& programs, const ForgeRepository& server, std::vector<std::string> what, std::string& problem) {
    what.insert(what.begin(), {"api", "--hostname", server.host});
    const ProgramResult result = RunForge(programs, server.isGitLab, std::move(what));
    Json answer = Json::parse(result.output, nullptr, false);
    // GraphQL gives what it could read also when one of the repositories is gone, and the program ends with a code then.
    if (!answer.is_discarded() && (!result.code || answer.contains("data"))) return answer;
    problem = WhyForgeFailed(result, server.isGitLab);
    return {};
}

std::string Lower(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

/// The path of a project as one part of an address.
std::string Encoded(std::string_view path) {
    std::string text;
    for (const char letter : path)
        if (std::isalnum(static_cast<unsigned char>(letter)) || letter == '-' || letter == '_' || letter == '.') text += letter;
        else text += std::format("%{:02X}", static_cast<unsigned char>(letter));
    return text;
}

// ─── What they answer ───────────────────────────────────────────────────────

/// A word that is not known yet counts as running, so that nothing is merged because of it.
PullChecks ChecksOf(const std::string& state) {
    if (state.empty()) return PullChecks::None;
    if (state == "skipped") return PullChecks::Skipped; // the author can ask for that in the words of a commit
    if (state == "success") return PullChecks::Green;
    if (state == "failure" || state == "error" || state == "failed" || state == "canceled") return PullChecks::Red;
    return PullChecks::Running;
}

/// GitHub leaves these out of the state of all checks: a workflow that waits until somebody lets it run, or that could not begin, has no
/// check, and one that still works may have no more than those that passed.
PullChecks WithSuites(PullChecks checks, const Json& node) {
    const Json& commits = PartOf(PartOf(node, "suites"), "nodes");
    if (!commits.is_array() || commits.empty()) return PullChecks::Unknown;
    const Json &commit = PartOf(commits.front(), "commit"), &suites = PartOf(PartOf(commit, "checkSuites"), "nodes");
    if (!suites.is_array()) return PullChecks::Unknown;
    bool isRunning = false, isRed = false;
    for (const Json& suite : suites) {
        const std::string conclusion = Lower(TextOf(suite, "conclusion"));
        if (conclusion == "action_required") return PullChecks::Held;
        // Without a check of its own, one that did not end is what GitHub makes for each app, also for those that never check anything.
        if (Lower(TextOf(suite, "status")) != "completed") isRunning |= TextOf(PartOf(suite, "app"), "slug") == "github-actions" || NumberOf(PartOf(suite, "checkRuns"), "totalCount") > 0;
        else isRed |= conclusion == "startup_failure" || (checks == PullChecks::None && conclusion != "success" && conclusion != "neutral" && conclusion != "skipped");
    }
    if (isRed || checks == PullChecks::Red) return PullChecks::Red;
    if (isRunning) return PullChecks::Running;
    // The words of the author keep away only the workflows for a push or a pull request, so others can have passed.
    const std::string words = Lower(TextOf(commit, "message"));
    const bool isSkipped = std::ranges::any_of(std::array{"[skip ci]", "[ci skip]", "[no ci]", "[skip actions]", "[actions skip]", "skip-checks:"}, [&](const char* each) { return words.contains(each); });
    return isSkipped ? PullChecks::Skipped : checks;
}

/// `person` is the login of GitLab, which does not say by itself who wrote it.
PullRequest PullOf(const Json& node, const ForgeRepository& repository, const std::string& person = {}) {
    PullRequest pull;
    pull.repository = repository;
    pull.title = TextOf(node, "title"), pull.updated = TextOf(node, "updatedAt");
    if (repository.isGitLab) {
        // GraphQL of GitLab gives this number as text.
        pull.number = std::atoi(TextOf(node, "iid").c_str());
        pull.url = TextOf(node, "webUrl"), pull.author = TextOf(PartOf(node, "author"), "username");
        pull.branch = TextOf(node, "sourceBranch"), pull.target = TextOf(node, "targetBranch"), pull.commit = TextOf(node, "diffHeadSha");
        pull.merge = Lower(TextOf(node, "detailedMergeStatus"));
        pull.checks = ChecksOf(Lower(TextOf(PartOf(node, "headPipeline"), "status")));
        pull.isMine = !person.empty() && pull.author == person, pull.isRefused = pull.merge == "requested_changes";
        return pull;
    }
    pull.number = static_cast<int>(NumberOf(node, "number"));
    pull.url = TextOf(node, "url"), pull.author = TextOf(PartOf(node, "author"), "login");
    pull.branch = TextOf(node, "headRefName"), pull.target = TextOf(node, "baseRefName"), pull.commit = TextOf(node, "headRefOid");
    pull.merge = Lower(TextOf(node, "mergeStateStatus"));
    if (const Json& commits = PartOf(PartOf(node, "commits"), "nodes"); commits.is_array() && !commits.empty())
        pull.checks = ChecksOf(Lower(TextOf(PartOf(PartOf(commits.front(), "commit"), "statusCheckRollup"), "state")));
    const Json& opinions = PartOf(PartOf(node, "latestOpinionatedReviews"), "nodes");
    pull.isMine = FlagOf(node, "viewerDidAuthor");
    pull.isRefused = opinions.is_array() && std::ranges::any_of(opinions, [](const Json& each) { return TextOf(each, "state") == "CHANGES_REQUESTED"; });
    return pull;
}

/// A repository in a question of GraphQL. The names go in as JSON, so that none of them is part of the question.
std::string Within(const ForgeRepository& repository, const std::string& fields) {
    if (repository.isGitLab) return std::format("project(fullPath:{}){{{}}}", Json(repository.path).dump(), fields);
    const size_t slash = repository.path.find('/');
    return std::format("repository(owner:{},name:{}){{{}}}", Json(repository.path.substr(0, slash)).dump(), Json(slash == std::string::npos ? "" : repository.path.substr(slash + 1)).dump(), fields);
}

/// Asks one server about some repositories at once.
void ReadSome(const ForgePrograms& programs, const std::vector<ForgeRepository>& some, ForgeNews& news) {
    const bool isGitLab = some.front().isGitLab;
    const std::string list = isGitLab ? std::format("mergeRequests(state:opened,draft:false,sort:UPDATED_DESC,first:50){{nodes{{{}}}}}", kGitLabFields)
                                      : std::format("pullRequests(states:OPEN,first:50,orderBy:{{field:UPDATED_AT,direction:DESC}}){{nodes{{{}}}}}", kGitHubFields);
    std::string question = isGitLab ? "query{currentUser{username}" : "query{rateLimit{limit remaining resetAt}";
    for (size_t i = 0; i < some.size(); ++i) question += std::format(" r{}:{}", i, Within(some[i], list));
    std::string problem;
    const Json answer = Ask(programs, some.front(), {"graphql", "-f", "query=" + question + "}"}, problem);
    const Json& data = PartOf(answer, "data");
    if (problem.empty() && !data.is_object()) problem = "The server did not understand the question of the editor";
    for (size_t i = 0; i < some.size(); ++i) {
        const Json& nodes = PartOf(PartOf(PartOf(data, std::format("r{}", i).c_str()), isGitLab ? "mergeRequests" : "pullRequests"), "nodes");
        if (!nodes.is_array()) {
            news.problems[some[i].Key()] = problem.empty() ? "It does not exist, or this login cannot see it" : problem;
            continue;
        }
        for (const Json& node : nodes)
            if (PullRequest pull = PullOf(node, some[i], TextOf(PartOf(data, "currentUser"), "username")); pull.number > 0 && !pull.commit.empty() && !FlagOf(node, "isDraft") && !FlagOf(node, "draft")) news.pulls.push_back(std::move(pull));
    }
    const Json& limit = PartOf(data, "rateLimit");
    if (!limit.is_object() || NumberOf(limit, "remaining") >= NumberOf(limit, "limit") * kLeftForThePerson) return;
    std::tm until = {};
    if (std::istringstream when(TextOf(limit, "resetAt")); when >> std::get_time(&until, "%Y-%m-%dT%H:%M:%S")) news.restsUntil = std::max(news.restsUntil, static_cast<int64_t>(_mkgmtime(&until)));
}

/// The servers where the person is logged in, without their repositories, and what is wrong with the others.
std::vector<ForgeRepository> Servers(const ForgePrograms& programs, bool isGitLab, std::vector<std::string>& problems) {
    std::vector<ForgeRepository> servers;
    const std::string login = isGitLab ? "glab auth login" : "gh auth login";
    const ProgramResult result = RunForge(programs, isGitLab, isGitLab ? std::vector<std::string>{"auth", "status", "--all"} : std::vector<std::string>{"auth", "status", "--json", "hosts"});
    if (!result.started) return problems.push_back(WhyForgeFailed(result, isGitLab)), servers;
    const auto refuse = [&](const std::string& host, const std::string& why) { problems.push_back(std::format("{}: {}. When it stays so, type in a terminal: {} --hostname {}", host, why.empty() ? "the login does not work" : why, login, host)); };
    bool isAny = false;
    if (isGitLab) { // each server is a line of its own, and what glab says about it is under it
        std::istringstream lines(result.output + "\n" + result.errors);
        std::string host, why;
        bool isIn = false;
        const auto end = [&] {
            if (host.empty()) return;
            isAny = true;
            if (isIn) servers.push_back({true, host, ""});
            else refuse(host, why);
            host.clear(), why.clear(), isIn = false;
        };
        for (std::string line; std::getline(lines, line);) {
            while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
            if (line.empty()) continue;
            if (!std::isspace(static_cast<unsigned char>(line.front()))) {
                end();
                if (!line.contains(' ')) host = line;
            } else if (!host.empty()) {
                isIn = isIn || line.contains("Logged in to " + host);
                if (const size_t at = line.find(host + ": "); why.empty() && at != std::string::npos) why = line.substr(at + host.size() + 2, 300);
            }
        }
        end();
    } else {
        const Json answer = Json::parse(result.output, nullptr, false), &hosts = PartOf(answer, "hosts");
        if (!hosts.is_object()) return problems.push_back("gh did not tell its logins: " + WhyForgeFailed(result, isGitLab)), servers;
        for (const auto& [host, logins] : hosts.items()) {
            if (!logins.is_array() || logins.empty()) continue;
            isAny = true;
            if (std::ranges::any_of(logins, [](const Json& each) { return TextOf(each, "state") == "success"; })) servers.push_back({false, host, ""});
            else refuse(host, TextOf(logins.front(), "error"));
        }
    }
    if (!isAny) problems.push_back(std::format("{} has no login. Type in a terminal: {}", isGitLab ? "glab" : "gh", login));
    return servers;
}

} // namespace

ForgeNews ReadPulls(const ForgePrograms& programs, const std::vector<ForgeRepository>& repositories) {
    ForgeNews news;
    news.repositories = repositories;
    std::vector<ForgeRepository> left = repositories;
    while (!left.empty()) {
        const ForgeRepository first = left.front();
        std::vector<ForgeRepository> some;
        std::erase_if(left, [&](const ForgeRepository& each) {
            if (each.isGitLab != first.isGitLab || each.host != first.host || some.size() == (first.isGitLab ? kProjectsAtOnce : kRepositoriesAtOnce)) return false;
            some.push_back(each);
            return true;
        });
        ReadSome(programs, some, news);
    }
    std::ranges::stable_sort(news.pulls, std::greater(), &PullRequest::updated);
    return news;
}

ForgeRepositories ReadRepositories(const ForgePrograms& programs) {
    ForgeRepositories known;
    for (const bool isGitLab : {false, true}) {
        for (const ForgeRepository& server : Servers(programs, isGitLab, known.problems)) {
            std::string problem;
            for (int page = 1; page <= kMostPages; ++page) {
                const std::string address = isGitLab ? "projects?membership=true&archived=false&simple=true&order_by=last_activity_at" : "user/repos?sort=pushed";
                const Json answer = Ask(programs, server, {std::format("{}&per_page=100&page={}", address, page)}, problem);
                if (!answer.is_array()) break;
                for (const Json& each : answer)
                    if (const std::string path = TextOf(each, isGitLab ? "path_with_namespace" : "full_name"); !path.empty() && !FlagOf(each, "archived")) known.all.push_back({isGitLab, server.host, path});
                if (answer.size() < 100) break;
            }
            if (!problem.empty()) known.problems.push_back(server.host + ": " + problem);
        }
    }
    return known;
}

namespace {

/// Where one of them is in the API of its server.
std::string AddressOf(const PullRequest& pull) {
    return pull.repository.isGitLab ? std::format("projects/{}/merge_requests/{}", Encoded(pull.repository.path), pull.number) : std::format("repos/{}/pulls/{}", pull.repository.path, pull.number);
}

constexpr const char* kNotThere = "It does not exist, or this login cannot see it";

/// What the server says about one, null with the reason when it does not. `person` gets the name of the login, in GitLab, and `lacks`
/// why the server left out a part of the answer, whose fields are null then.
Json AskAbout(const ForgePrograms& programs, const PullRequest& pull, const std::string& fields, std::string& problem, std::string* person = nullptr, std::string* lacks = nullptr) {
    const std::string field = pull.repository.isGitLab ? std::format("mergeRequest(iid:\"{}\"){{{}}}", pull.number, fields) : std::format("pullRequest(number:{}){{{}}}", pull.number, fields);
    const Json answer = Ask(programs, pull.repository, {"graphql", "-f", std::format("query=query{{{}r0:{}}}", person ? "currentUser{username} " : "", Within(pull.repository, field))}, problem);
    if (!problem.empty()) return {};
    if (person) *person = TextOf(PartOf(PartOf(answer, "data"), "currentUser"), "username");
    if (const Json& errors = PartOf(answer, "errors"); lacks && errors.is_array() && !errors.empty()) *lacks = "Only a part of the answer came: " + TextOf(errors.front(), "message");
    const Json& node = PartOf(PartOf(PartOf(answer, "data"), "r0"), pull.repository.isGitLab ? "mergeRequest" : "pullRequest");
    if (!node.is_object()) problem = kNotThere;
    return node;
}

/// The servers cut large changes, and GitLab does not say so. What came is counted against what the server knows.
std::string WhatIsMissing(const Json& node, bool isGitLab, const std::string& diff) {
    const Json& counts = isGitLab ? PartOf(node, "diffStatsSummary") : node;
    const int files = static_cast<int>(NumberOf(counts, isGitLab ? "fileCount" : "changedFiles", -1)), added = static_cast<int>(NumberOf(counts, "additions", -1)), removed = static_cast<int>(NumberOf(counts, "deletions", -1));
    if (files < 0 || added < 0 || removed < 0) return "The server did not say how many files changed, so nobody knows if all of them are here";
    int cameAdded = 0, cameRemoved = 0;
    const std::vector<ChangedFile> came = FilesOf(diff);
    for (const ChangedFile& file : came) {
        cameAdded += CountOf(file.lines, DiffLine::Kind::Added), cameRemoved += CountOf(file.lines, DiffLine::Kind::Removed);
        if (file.isCut) return "The changes of " + file.path + " are cut in the middle";
    }
    if (static_cast<int>(came.size()) != files) return std::format("The server gave {} of the {} files that changed", came.size(), files);
    if (cameAdded != added || cameRemoved != removed) return std::format("The server gave +{} -{} of the lines that changed, which are +{} -{}", cameAdded, cameRemoved, added, removed);
    return "";
}

} // namespace

PullContent ReadPull(const ForgePrograms& programs, const PullRequest& pull) {
    constexpr int kMostTries = 3;
    const bool isGitLab = pull.repository.isGitLab;
    const std::string fields = isGitLab ? std::string(kGitLabFields) + " description diffStatsSummary{fileCount additions deletions} diffRefs{baseSha startSha}" : std::string(kGitHubFields) + " body changedFiles additions deletions";
    std::vector<std::string> what = {"api", "--hostname", pull.repository.host, AddressOf(pull) + (isGitLab ? "/raw_diffs" : "")};
    if (!isGitLab) what.insert(what.end(), {"-H", "Accept: application/vnd.github.diff"});
    for (int i = 0; i < kMostTries; ++i) {
        PullContent content;
        content.pull = pull;
        const Json node = AskAbout(programs, pull, fields, content.problem);
        if (!content.problem.empty()) return content;
        content.pull = PullOf(node, pull.repository), content.pull.isMine = pull.isMine;
        content.body = TextOf(node, isGitLab ? "description" : "body");
        content.base = TextOf(PartOf(node, "diffRefs"), "baseSha"), content.start = TextOf(PartOf(node, "diffRefs"), "startSha");
        const ProgramResult diff = RunForge(programs, isGitLab, what);
        if (!diff.started || diff.code) return content.problem = "The changes could not be read: " + WhyForgeFailed(diff, isGitLab), content;
        content.diff = diff.output;
        content.missing = WhatIsMissing(node, isGitLab, content.diff);
        // Both servers give the changes of now, and not those of a commit.
        const PullRequest after = PullOf(AskAbout(programs, pull, isGitLab ? "iid diffHeadSha targetBranch" : "number headRefOid baseRefName", content.problem), pull.repository);
        if (!content.problem.empty() || (after.commit == content.pull.commit && after.target == content.pull.target)) return content;
    }
    PullContent content;
    content.pull = pull;
    content.problem = "It changed each time that it was read";
    return content;
}

std::string ReadArchive(const ForgePrograms& programs, const ForgeRepository& repository, const std::string& commit) {
    constexpr size_t kLargest = 64u << 20;
    const std::string address = repository.isGitLab ? std::format("projects/{}/repository/archive.zip?sha={}", Encoded(repository.path), commit) : std::format("repos/{}/zipball/{}", repository.path, commit);
    const ProgramResult result = RunForge(programs, repository.isGitLab, {"api", "--hostname", repository.host, address}, {}, kLargest);
    return !result.started || result.code ? "" : result.output;
}

namespace {

/// Changes something of one of them.
ForgeAnswer Write(const ForgePrograms& programs, const PullRequest& pull, const char* method, const char* where, const Json& what) {
    const bool isGitLab = pull.repository.isGitLab;
    std::vector<std::string> arguments = {"api", "--hostname", pull.repository.host, AddressOf(pull) + where, "--method", method, "--input", "-"};
    if (isGitLab) arguments.insert(arguments.end(), {"-H", "Content-Type: application/json"});
    const ProgramResult result = RunForge(programs, isGitLab, std::move(arguments), OneLine(what));
    ForgeAnswer answer;
    if (result.started && !result.code) {
        const Json said = Json::parse(result.output, nullptr, false);
        answer.isMerged = FlagOf(said, "merged") || TextOf(said, "state") == "merged";
        return answer;
    }
    answer.problem = WhyForgeFailed(result, isGitLab);
    answer.isUnsure = result.started && !(result.output + result.errors).contains("HTTP 4"); // the server refused it, so it is not there
    return answer;
}

/// Changes something of GitHub that only its GraphQL can.
ForgeAnswer Mutate(const ForgePrograms& programs, const ForgeRepository& server, const std::string& what) {
    ForgeAnswer answer;
    const Json said = Ask(programs, server, {"graphql", "-f", "query=mutation{" + what + "}"}, answer.problem);
    answer.isUnsure = !answer.problem.empty();
    if (const Json& errors = PartOf(said, "errors"); errors.is_array() && !errors.empty()) answer.problem = "gh: " + TextOf(errors.front(), "message");
    return answer;
}

/// The way that the person used there last, or the one of the repository, as GitHub says. Empty when it is not allowed there and
/// several others are, because then somebody has to choose.
std::string WayOf(const Json& repository) {
    std::vector<std::string> allowed;
    for (const auto& [way, flag] : {std::pair("merge", "mergeCommitAllowed"), std::pair("squash", "squashMergeAllowed"), std::pair("rebase", "rebaseMergeAllowed")})
        if (FlagOf(repository, flag)) allowed.emplace_back(way);
    const std::string usual = Lower(TextOf(repository, "viewerDefaultMergeMethod"));
    return std::ranges::contains(allowed, usual) ? usual : allowed.size() == 1 ? allowed.front() : "";
}

/// One that has a file and no line says the file in its text.
std::string Named(const PullComment& comment) { return comment.file.empty() ? comment.text : std::format("`{}`: {}", comment.file, comment.text); }

/// All of them in one review of GitHub.
Json ReviewOf(const PullRequest& pull, const std::vector<PullComment>& comments) {
    std::string body;
    Json lines = Json::array();
    for (const PullComment& comment : comments)
        if (comment.line) lines.push_back({{"path", comment.file}, {"line", comment.line}, {"side", "RIGHT"}, {"body", comment.text}});
        else body += (body.empty() ? "" : "\n\n") + Named(comment);
    if (body.empty()) body = "Comments on " + pull.commit.substr(0, 8); // the server wants a text
    return {{"commit_id", pull.commit}, {"event", "COMMENT"}, {"body", body}, {"comments", lines}};
}

/// The servers may write the ends of the lines in another way.
bool IsSameText(std::string one, std::string other) {
    for (std::string* text : {&one, &other}) std::erase_if(*text, [](unsigned char letter) { return std::isspace(letter); });
    return one == other;
}

} // namespace

PullStanding ReadStanding(const ForgePrograms& programs, const PullRequest& pull) {
    const bool isGitLab = pull.repository.isGitLab;
    const std::string fields = isGitLab ? std::string(kGitLabFields) + " state userPermissions{canMerge canApprove} approvedBy{nodes{username}}"
                                        : std::string(kGitHubFields) + " id state reviewDecision isMergeQueueEnabled isInMergeQueue viewerLatestReview{id state commit{oid}} "
                                                                       "baseRef{refUpdateRule{requiredStatusCheckContexts}} "
                                                                       "suites:commits(last:1){nodes{commit{message checkSuites(first:100){nodes{status conclusion app{slug} checkRuns{totalCount}}}}}} "
                                                                       "repository{viewerPermission viewerDefaultMergeMethod mergeCommitAllowed squashMergeAllowed rebaseMergeAllowed}";
    PullStanding now;
    std::string person, lacks;
    const Json node = AskAbout(programs, pull, fields, now.problem, isGitLab ? &person : nullptr, &lacks);
    now.isGone = now.problem == kNotThere;
    if (now.problem.empty()) now.problem = lacks; // a check that failed can be what is not there
    if (!now.problem.empty()) return now;
    now.pull = PullOf(node, pull.repository, person);
    const std::string state = Lower(TextOf(node, "state"));
    now.isOpen = state == "open" || state == "opened", now.isMerged = state == "merged";
    now.isDraft = FlagOf(node, "isDraft") || FlagOf(node, "draft");
    if (isGitLab) {
        const Json &may = PartOf(node, "userPermissions"), &by = PartOf(PartOf(node, "approvedBy"), "nodes");
        now.isByPerson = now.pull.isMine;
        now.canApprove = FlagOf(may, "canApprove"), now.canMerge = FlagOf(may, "canMerge");
        now.needsApproval = now.pull.merge == "not_approved", now.isRefused = now.pull.isRefused;
        if (by.is_array() && !person.empty() && std::ranges::any_of(by, [&](const Json& each) { return TextOf(each, "username") == person; })) now.approval = person, now.approvedCommit = now.pull.commit;
        return now;
    }
    const Json &repository = PartOf(node, "repository"), &review = PartOf(node, "viewerLatestReview");
    const std::string permission = TextOf(repository, "viewerPermission"), decision = TextOf(node, "reviewDecision");
    now.id = TextOf(node, "id"), now.way = WayOf(repository);
    now.pull.checks = WithSuites(now.pull.checks, node);
    const Json &wanted = PartOf(PartOf(PartOf(node, "baseRef"), "refUpdateRule"), "requiredStatusCheckContexts");
    now.wantsChecks = wanted.is_array() && !wanted.empty();
    now.isByPerson = now.pull.isMine;
    now.canMerge = permission == "ADMIN" || permission == "MAINTAIN" || permission == "WRITE";
    now.canApprove = now.canMerge && !now.isByPerson; // GitHub takes an approval of others too, and it does not count
    now.needsApproval = now.pull.merge == "blocked" && decision == "REVIEW_REQUIRED", now.isRefused = decision == "CHANGES_REQUESTED" || now.pull.isRefused; // without a rule that wants reviews there may be no decision
    now.hasQueue = FlagOf(node, "isMergeQueueEnabled"), now.isInQueue = FlagOf(node, "isInMergeQueue");
    if (TextOf(review, "state") == "APPROVED") now.approval = TextOf(review, "id"), now.approvedCommit = TextOf(PartOf(review, "commit"), "oid");
    return now;
}

ForgeAnswer ApprovePull(const ForgePrograms& programs, const PullRequest& pull) {
    if (pull.repository.isGitLab) return Write(programs, pull, "POST", "/approve", {{"sha", pull.commit}});
    return Write(programs, pull, "POST", "/reviews", {{"commit_id", pull.commit}, {"event", "APPROVE"}});
}

ForgeAnswer TakeApprovalBack(const ForgePrograms& programs, const PullRequest& pull, const std::string& approval) {
    if (pull.repository.isGitLab) return Write(programs, pull, "POST", "/unapprove", Json::object());
    return Mutate(programs, pull.repository, std::format("dismissPullRequestReview(input:{{pullRequestReviewId:{},message:\"It was for a commit that is not the last one any more\"}}){{pullRequestReview{{state}}}}", Json(approval).dump()));
}

ForgeAnswer MergePull(const ForgePrograms& programs, const PullStanding& standing) {
    const PullRequest& pull = standing.pull;
    if (pull.repository.isGitLab) return Write(programs, pull, "PUT", "/merge", {{"sha", pull.commit}});
    if (standing.hasQueue) return Mutate(programs, pull.repository, std::format("enqueuePullRequest(input:{{pullRequestId:{},expectedHeadOid:{}}}){{mergeQueueEntry{{id}}}}", Json(standing.id).dump(), Json(pull.commit).dump()));
    return Write(programs, pull, "PUT", "/merge", {{"sha", pull.commit}, {"merge_method", standing.way}});
}

SentComments SendComments(const ForgePrograms& programs, const PullContent& content, const std::vector<PullComment>& comments) {
    const PullRequest& pull = content.pull;
    const bool isGitLab = pull.repository.isGitLab;
    SentComments sent;
    const auto send = [&](const char* where, const Json& what, size_t count) {
        const ForgeAnswer answer = Write(programs, pull, "POST", where, what);
        if (answer.problem.empty()) return sent.count += count, true;
        sent.problem = answer.problem, sent.isUnsure = answer.isUnsure;
        return false;
    };
    if (!isGitLab) {
        send("/reviews", ReviewOf(pull, comments), comments.size());
        return sent;
    }
    for (const PullComment& comment : comments) {
        Json what = {{"body", comment.line ? comment.text : Named(comment)}};
        if (comment.line) {
            Json& place = what["position"] = {{"position_type", "text"}, {"base_sha", content.base}, {"start_sha", content.start}, {"head_sha", pull.commit}, {"old_path", comment.from.empty() ? comment.file : comment.from}, {"new_path", comment.file}, {"new_line", comment.line}};
            if (comment.before) place["old_line"] = comment.before;
        }
        if (!send("/discussions", what, 1)) break;
    }
    return sent;
}

SentComments FindComments(const ForgePrograms& programs, const PullContent& content, const std::vector<PullComment>& comments) {
    const PullRequest& pull = content.pull;
    SentComments sent;
    if (!pull.repository.isGitLab) {
        const Json node = AskAbout(programs, pull, "reviews(last:50){nodes{viewerDidAuthor state body commit{oid} comments(first:100){totalCount nodes{path body}}}}", sent.problem);
        const Json mine = ReviewOf(pull, comments), &lines = PartOf(mine, "comments");
        const auto isMine = [&](const Json& review) {
            const Json &there = PartOf(review, "comments"), &nodes = PartOf(there, "nodes");
            return FlagOf(review, "viewerDidAuthor") && TextOf(PartOf(review, "commit"), "oid") == pull.commit && IsSameText(TextOf(review, "body"), TextOf(mine, "body")) && nodes.is_array() &&
                   static_cast<size_t>(NumberOf(there, "totalCount")) == lines.size() &&
                   std::ranges::all_of(nodes, [&](const Json& one) { return std::ranges::any_of(lines, [&](const Json& other) { return TextOf(one, "path") == TextOf(other, "path") && IsSameText(TextOf(one, "body"), TextOf(other, "body")); }); });
        };
        const Json& reviews = PartOf(PartOf(node, "reviews"), "nodes");
        if (sent.problem.empty() && !reviews.is_array()) sent.problem = "The server did not tell its reviews";
        if (sent.problem.empty() && std::ranges::any_of(reviews, isMine)) sent.count = comments.size();
    } else {
        Json notes = Ask(programs, pull.repository, {AddressOf(pull) + "/notes?sort=desc&per_page=100"}, sent.problem);
        if (sent.problem.empty() && !notes.is_array()) sent.problem = "The server did not tell its comments";
        while (sent.problem.empty() && sent.count < comments.size()) { // they were sent one after the other
            const PullComment& comment = comments[sent.count];
            const auto found = std::ranges::find_if(notes, [&](const Json& note) {
                const Json& place = PartOf(note, "position");
                if (comment.line && (TextOf(place, "head_sha") != pull.commit || TextOf(place, "new_path") != comment.file || static_cast<int>(NumberOf(place, "new_line")) != comment.line)) return false;
                return IsSameText(TextOf(note, "body"), comment.line ? comment.text : Named(comment));
            });
            if (found == notes.end()) break;
            notes.erase(found);
            ++sent.count;
        }
    }
    sent.isUnsure = !sent.problem.empty();
    if (!sent.isUnsure && sent.count < comments.size()) sent.problem = "The window was closed before all of them were sent. These are not there yet, so you can send them.";
    return sent;
}

// ─── The file ───────────────────────────────────────────────────────────────

Json ToJson(const ForgeRepository& repository) { return {{"server", repository.isGitLab ? "gitlab" : "github"}, {"host", repository.host}, {"path", repository.path}}; }

ForgeRepository RepositoryFrom(const Json& json) { return {TextOf(json, "server") == "gitlab", TextOf(json, "host"), TextOf(json, "path")}; }

Json ToJson(const PullRequest& pull) {
    return {{"repository", ToJson(pull.repository)}, {"number", pull.number}, {"title", pull.title}, {"url", pull.url}, {"author", pull.author}, {"branch", pull.branch},
            {"target", pull.target}, {"commit", pull.commit}, {"updated", pull.updated}, {"checks", static_cast<int>(pull.checks)}, {"merge", pull.merge}, {"isMine", pull.isMine}, {"isRefused", pull.isRefused}};
}

PullRequest PullFrom(const Json& json) {
    return {RepositoryFrom(PartOf(json, "repository")), static_cast<int>(NumberOf(json, "number")), TextOf(json, "title"), TextOf(json, "url"), TextOf(json, "author"), TextOf(json, "branch"),
            TextOf(json, "target"), TextOf(json, "commit"), TextOf(json, "updated"), static_cast<PullChecks>(std::clamp(static_cast<int>(NumberOf(json, "checks")), 0, static_cast<int>(PullChecks::Unknown))), TextOf(json, "merge"), FlagOf(json, "isMine"), FlagOf(json, "isRefused")};
}

} // namespace next
