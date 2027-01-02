#pragma once
#include "platform/json_text.h"
#include "pulls/forge_program.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

/// A repository of GitHub or a project of GitLab.
struct ForgeRepository {
    ForgeRepository() = default;
    ForgeRepository(bool isOnGitLab, std::string server, std::string name) : isGitLab(isOnGitLab), host(std::move(server)), path(std::move(name)) {}
    bool operator==(const ForgeRepository&) const = default;

    bool isGitLab = false;
    std::string host;
    /// "owner/name", in GitLab with all its groups.
    std::string path;

    std::string Key() const { return host + "/" + path; }
};

/// None is when the server knows of none. Held ones wait until somebody lets them run, such as the workflows of a stranger. Skipped
/// ones never run, and nobody knows of Unknown ones what they are.
enum class PullChecks { None, Running, Green, Red, Held, Skipped, Unknown };

/// A pull request, or a merge request of GitLab, as its server told it.
struct PullRequest {
    ForgeRepository repository;
    int number = 0;
    std::string title;
    std::string url;
    std::string author;
    std::string branch;
    std::string target;
    /// The last commit of its branch.
    std::string commit;
    std::string updated;
    PullChecks checks = PullChecks::None;
    /// If it can be merged, in the word of the server and in lower case, such as "clean" or "not_approved".
    std::string merge;
    /// The person of this login wrote it.
    bool isMine = false;
    /// Somebody who may write there asked for changes. GitLab tells it only where that keeps it from the merge.
    bool isRefused = false;

    /// What tells it apart from all the others, such as "github.com/owner/name#12".
    std::string Key() const { return repository.Key() + "#" + std::to_string(number); }
};

/// What the servers said about the chosen repositories.
struct ForgeNews {
    /// Those that were asked about.
    std::vector<ForgeRepository> repositories;
    /// Open and not a draft, those that changed last first.
    std::vector<PullRequest> pulls;
    /// Why a repository could not be read, by its key.
    std::map<std::string, std::string> problems;
    /// When GitHub may be asked again, in seconds since 1970. 0 when there is enough left of its limit.
    int64_t restsUntil = 0;
};

/// What the person can choose from, and what is missing, for people.
struct ForgeRepositories {
    std::vector<ForgeRepository> all;
    std::vector<std::string> problems;
};

/// The text and the changes of one, read when its page opens.
struct PullContent {
    PullRequest pull;
    std::string body;
    std::string diff;
    /// Where the changes begin, in GitLab. A comment on a line needs both.
    std::string base;
    std::string start;
    /// Empty when it was read.
    std::string problem;
    /// Why the diff is not all of what changed, empty when it is.
    std::string missing;
};

/// A comment about a line, as a server takes it.
struct PullComment {
    std::string file;
    /// The path that the file had before.
    std::string from;
    /// In the new file, and in the old one when the line did not change. Without a line it is about the whole.
    int line = 0;
    int before = 0;
    std::string text;
};
/// How many of them are there, the first ones, and why the others are not. `isUnsure` is when the next one may be there too.
struct SentComments {
    size_t count = 0;
    std::string problem;
    bool isUnsure = false;
};

/// What the server says right before one of them is approved or merged, about it and about the person.
struct PullStanding {
    PullRequest pull;
    /// Why nobody knows. `isGone` is when the server does know, and there is none for this login.
    std::string problem;
    bool isGone = false;
    bool isOpen = false;
    bool isMerged = false;
    bool isDraft = false;
    bool isByPerson = false;
    bool canApprove = false;
    bool canMerge = false;
    /// The rules of the repository want an approval that is not there.
    bool needsApproval = false;
    bool isRefused = false;
    /// The rules of the target branch want checks. GitHub does not show one of them before it began.
    bool wantsChecks = false;
    /// The approval of the person that counts now, empty when there is none, and its commit. GitLab does not tell the commit, and
    /// then it is the last one.
    std::string approval;
    std::string approvedCommit;
    bool hasQueue = false;
    bool isInQueue = false;
    /// How GitHub merges it when the person does not choose: "merge", "squash" or "rebase". GitLab decides by itself.
    std::string way;
    /// Its name in the questions to GitHub.
    std::string id;
};

/// What came of a change on the server.
struct ForgeAnswer {
    /// Empty when the server did it.
    std::string problem;
    /// Nobody knows if the server did it, because the connection broke.
    bool isUnsure = false;
    bool isMerged = false;
};

// These ask the servers and wait for them, so they are never called on the thread of the window.
ForgeNews ReadPulls(const ForgePrograms& programs, const std::vector<ForgeRepository>& repositories);
ForgeRepositories ReadRepositories(const ForgePrograms& programs);
/// The content of one commit: the commit is read again after the changes, and all of it again when it is another one then.
PullContent ReadPull(const ForgePrograms& programs, const PullRequest& pull);
/// All the files of a commit as a .zip, empty when they are too many or do not come.
std::string ReadArchive(const ForgePrograms& programs, const ForgeRepository& repository, const std::string& commit);
/// Writes them in the name of the person, on the commit of `content`. GitHub takes all of them at once, and GitLab one by one.
SentComments SendComments(const ForgePrograms& programs, const PullContent& content, const std::vector<PullComment>& comments);
/// How many of them, the first ones, are at the server already, for a window that was closed before the answer came. Sends nothing.
SentComments FindComments(const ForgePrograms& programs, const PullContent& content, const std::vector<PullComment>& comments);
PullStanding ReadStanding(const ForgePrograms& programs, const PullRequest& pull);
/// Approves the commit of `pull` in the name of the person, and no other one.
ForgeAnswer ApprovePull(const ForgePrograms& programs, const PullRequest& pull);
/// Takes the approval of the person back, which is the one that ReadStanding told.
ForgeAnswer TakeApprovalBack(const ForgePrograms& programs, const PullRequest& pull, const std::string& approval);
/// Merges it in the way of the server, or puts it in the merge queue. The server refuses it when the commit is another one by now.
ForgeAnswer MergePull(const ForgePrograms& programs, const PullStanding& standing);

Json ToJson(const ForgeRepository& repository);
ForgeRepository RepositoryFrom(const Json& json);
Json ToJson(const PullRequest& pull);
PullRequest PullFrom(const Json& json);

} // namespace next
