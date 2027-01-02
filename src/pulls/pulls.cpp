#include "pulls/pulls.h"
#include "agent/claude_link.h"
#include "app/app.h"
#include "platform/host.h"
#include "pulls/notice.h"
#include "remote/channel.h"
#include "settings/settings.h"
#include <algorithm>
#include <ctime>
#include <format>
#include <imgui.h>
#include <windows.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kStateFile = "state.json";
constexpr const char* kListFile = "list.json";
constexpr unsigned long kLongestTurn = 500; // milliseconds
constexpr double kLookEvery = 1;
// Seconds between two questions to the servers.
constexpr double kOften = 60;
constexpr double kSeldom = 5 * 60;
constexpr double kMostAfterFailure = 15 * 60;
/// For so long after something changed, it asks often.
constexpr double kStaysLively = 30 * 60;
/// A program that says nothing for so long is given up.
constexpr double kLongestAnswer = 2 * 60;
/// More than these at once are one notice with their number.
constexpr size_t kToldOneByOne = 3;
/// The servers tell no more than this for each repository, so one that is missing then may still be open.
constexpr size_t kMostOfRepository = 50;
/// Reviews that are remembered, the last ones.
constexpr size_t kMostReviews = 200;
/// The person stopped writing in a comment for so long.
constexpr double kWritesAfter = 0.5;
/// Until something that could not be written is written again.
constexpr double kKeepsAfter = 2;
/// After the id of a review, while its comments are sent.
constexpr const char* kSends = "-sends";
/// The same, while it is approved and merged.
constexpr const char* kMerging = "-merges";
/// A review that so many windows did not live to end is not begun again by itself.
constexpr int kMostRestarts = 3;
constexpr const char* kLookFirst = "Look in the browser before you send again";

int64_t Clock() { return static_cast<int64_t>(std::time(nullptr)); }

std::set<std::string> SetOf(const Json& list) {
    std::set<std::string> set;
    if (list.is_array())
        for (const Json& each : list)
            if (each.is_string()) set.insert(each.get<std::string>());
    return set;
}

fs::file_time_type TimeOf(const fs::path& file) {
    std::error_code problem;
    const fs::file_time_type time = fs::last_write_time(file, problem);
    return problem ? fs::file_time_type() : time;
}

/// A review found problems, and nobody was told yet that the pull request changed after it.
bool HasProblems(const Json& review) { return TextOf(review, "state") == "problems" && !FlagOf(review, "isAnswered"); }

/// The window that asks does it at once when this number is another one.
void Want(Json& state) { state["wanted"] = static_cast<int64_t>(NumberOf(state, "wanted")) + 1; }

/// The approval of the editor is for an older commit than the one of now.
bool IsApprovalOld(const PullReview& review, const PullRequest* now) {
    return now && !review.merge.approvedCommit.empty() && now->commit != review.merge.approvedCommit && !review.merge.IsActive() && review.merge.state != MergeState::Merged;
}

/// Goes on from a clean review to the merge, or says why not.
void BeginMerge(PullMerge& merge, const std::string& unseen) {
    merge.isWanted = true, merge.note.clear();
    merge.state = unseen.empty() ? MergeState::Waiting : MergeState::Stopped;
    merge.why = unseen.empty() ? "" : "The review is not complete, so it was not approved. Look at the rest, and merge it in the browser";
}

/// If the window in front of the screen is one of the editor.
bool IsEditorInFront() {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process && IsEditor(process);
}

} // namespace

Pulls::Pulls() : m_notice(std::make_unique<Notice>()) {}
Pulls::~Pulls() { WriteDrafts(); }

void Pulls::Open(const fs::path& store, ForgePrograms programs) {
    m_programs = std::move(programs);
    if (!store.empty()) m_folder = store / "pulls", SweepReviews(m_folder);
    FollowFiles();
    m_told = m_newsNumber; // what came before this window opened is in the list
    m_nextAsk = 0;
}

// ─── The files ──────────────────────────────────────────────────────────────

void Pulls::TakeState(const Json& state) {
    m_state = state.is_object() ? state : Json::object();
    m_chosen.clear();
    if (const Json& list = PartOf(m_state, "repositories"); list.is_array())
        for (const Json& each : list) m_chosen.push_back(RepositoryFrom(each));
    m_seen = SetOf(PartOf(m_state, "seen"));
    m_wanted = static_cast<int64_t>(NumberOf(m_state, "wanted"));
    const std::map<std::string, PullReview> before = std::exchange(m_reviews, {});
    if (const Json& reviews = PartOf(m_state, "reviews"); reviews.is_object())
        for (const auto& [key, review] : reviews.items()) m_reviews[key] = ReviewFrom(review);
    std::erase_if(m_unwritten, [&](const std::string& key) { // another window started a new one, or removed it
        const auto now = m_reviews.find(key);
        const auto old = before.find(key);
        if (now == m_reviews.end() || old == before.end() || now->second.id != old->second.id) return true;
        now->second.draft = old->second.draft;
        return false;
    });
    std::erase_if(m_pulls, [&](const PullRequest& pull) { return !IsChosen(pull.repository); });
    std::erase_if(m_problems, [&](const auto& each) { return std::ranges::none_of(m_chosen, [&](const ForgeRepository& repository) { return repository.Key() == each.first; }); });
}

void Pulls::TakeList(const Json& list) {
    m_pulls.clear(), m_problems.clear(), m_news.clear();
    if (const Json& pulls = PartOf(list, "pulls"); pulls.is_array())
        for (const Json& each : pulls)
            if (PullRequest pull = PullFrom(each); IsChosen(pull.repository)) m_pulls.push_back(std::move(pull));
    if (const Json& problems = PartOf(list, "problems"); problems.is_object())
        for (const auto& [key, text] : problems.items())
            if (text.is_string()) m_problems[key] = text.get<std::string>();
    std::ranges::copy(SetOf(PartOf(list, "news")), std::back_inserter(m_news));
    m_newsNumber = static_cast<int64_t>(NumberOf(list, "newsNumber"));
    m_asked = static_cast<int64_t>(NumberOf(list, "asked"));
}

bool Pulls::FollowFiles() {
    if (m_folder.empty()) return false;
    if (const auto time = TimeOf(m_folder / kStateFile); time != m_stateTime)
        if (const Json state = Json::parse(ReadFile(m_folder / kStateFile), nullptr, false); state.is_object()) m_stateTime = time, TakeState(state);
    const auto time = TimeOf(m_folder / kListFile);
    if (time == m_listTime) return false;
    const Json list = Json::parse(ReadFile(m_folder / kListFile), nullptr, false);
    if (!list.is_object()) return false;
    m_listTime = time;
    TakeList(list);
    return true;
}

bool Pulls::Change(const std::function<void(Json&)>& change) {
    if (m_folder.empty()) {
        Json state = m_state;
        change(state);
        TakeState(state);
        return true;
    }
    const FileTurn turn(m_folder / kStateFile, kLongestTurn);
    if (!turn.IsMine()) return false; // what another window writes now would be lost, or this
    Json state = Json::parse(ReadFile(m_folder / kStateFile), nullptr, false);
    if (!state.is_object()) state = m_state;
    change(state);
    TakeState(state);
    return WriteWhole(m_folder / kStateFile, JsonText(state)).empty();
}

// ─── What the person does ───────────────────────────────────────────────────

bool Pulls::IsChosen(const ForgeRepository& repository) const { return std::ranges::contains(m_chosen, repository); }

void Pulls::Choose(const ForgeRepository& repository, bool isChosen) {
    Change([&](Json& state) {
        Json list = Json::array();
        for (const Json& each : PartOf(state, "repositories"))
            if (!(RepositoryFrom(each) == repository)) list.push_back(each);
        if (isChosen) list.push_back(ToJson(repository));
        state["repositories"] = std::move(list);
        if (!isChosen && state.contains("looked")) {
            std::set<std::string> looked = SetOf(state["looked"]);
            looked.erase(repository.Key());
            state["looked"] = looked;
        }
        if (isChosen) Want(state);
    });
}

void Pulls::Refresh() { Change(Want); }

void Pulls::MarkSeen(const PullRequest& pull) {
    if (!IsNew(pull)) return;
    Change([key = pull.Key()](Json& state) {
        std::set<std::string> seen = SetOf(PartOf(state, "seen"));
        seen.insert(key);
        state["seen"] = seen;
    });
}

const PullRequest* Pulls::Find(std::string_view key) const {
    const auto found = std::ranges::find_if(m_pulls, [&](const PullRequest& pull) { return pull.Key() == key; });
    return found == m_pulls.end() ? nullptr : &*found;
}

size_t Pulls::NewCount() const {
    return static_cast<size_t>(std::ranges::count_if(m_pulls, [&](const PullRequest& pull) { return IsNew(pull); }));
}

std::string Pulls::TabTitle(std::string_view document) const {
    const std::string_view key = document.substr(std::min(kPullDocument.size(), document.size()));
    const PullRequest* pull = Find(key);
    return pull ? std::format("#{} {}", pull->number, pull->title) : std::string(key.substr(std::min(key.size(), key.rfind('#'))));
}

std::string Pulls::State() const {
    Json pulls = Json::array();
    for (const PullRequest& pull : m_pulls) pulls.push_back({{"key", pull.Key()}, {"title", pull.title}, {"new", IsNew(pull)}, {"checks", static_cast<int>(pull.checks)}, {"merge", pull.merge}});
    Json chosen = Json::array();
    for (const ForgeRepository& repository : m_chosen) chosen.push_back(repository.Key());
    Json reviews = Json::object(), merges = Json::object();
    for (const auto& [key, review] : m_reviews) reviews[key] = ToJson(review)["state"], merges[key] = NameOf(review.merge.state);
    return OneLine({{"asks", m_turn != nullptr || (m_folder.empty() && !m_programs.isOff)}, {"asked", m_asked}, {"chosen", chosen}, {"list", pulls}, {"problems", m_problems}, {"told", m_told}, {"said", m_said}, {"asking", m_asking.IsWorking()}, {"rounds", m_rounds}, {"merges", merges}, {"reviews", reviews}});
}

// ─── The review ─────────────────────────────────────────────────────────────

const PullReview* Pulls::ReviewOf(const std::string& key) const {
    const auto found = m_reviews.find(key);
    return found == m_reviews.end() || found->second.state == ReviewState::None ? nullptr : &found->second;
}

const std::string* Pulls::StepOf(const std::string& key) const {
    const auto work = m_works.find(key);
    return work == m_works.end() ? nullptr : &work->second->Step();
}

const MergeWork* Pulls::MergeOf(const std::string& key) const {
    const auto work = m_merges.find(key);
    return work == m_merges.end() ? nullptr : work->second.get();
}

std::string Pulls::WhyNoReview(const App& app, const std::string& key) const {
    const PullReview* review = ReviewOf(key);
    if (m_folder.empty()) return "This editor remembers nothing, so it has no place for a review";
    if (!app.chat.HasProgram()) return "Claude Code was not found on this computer";
    if (m_works.contains(key) || (review && review->state == ReviewState::Working)) return "Another window of the editor reviews it now";
    if (review && review->merge.IsActive()) return "It is on its way to the merge";
    if (m_merges.contains(key)) return "Your approval of an older commit is taken back now";
    if (review && review->isSending) return "Its comments are on their way";
    if (review && review->draft != review->problems && !review->draft.empty()) return "Send or discard your comments first: a new review writes new ones";
    return "";
}

std::string Pulls::HeldReview(const App& app) { return HeldText(app.chat.shared.accounts.InUse(), GetSettings().Text("agent.model")); }

bool Pulls::ChangeReview(const std::string& key, const std::string& id, const std::function<void(PullReview&)>& change) {
    bool isThere = false;
    const bool isWritten = Change([&](Json& state) {
        const Json& reviews = PartOf(state, "reviews");
        PullReview review = ReviewFrom(PartOf(reviews, key.c_str()));
        if (!reviews.is_object() || !reviews.contains(key) || review.id != id) return;
        isThere = true;
        change(review);
        state["reviews"][key] = ToJson(review);
    });
    return isThere && isWritten;
}

void Pulls::StartReview(App& app, const PullRequest& pull, bool isToMerge) {
    const std::string key = pull.Key();
    if (!WhyNoReview(app, key).empty() || !HeldReview(app).empty()) return;
    WriteDrafts();
    PullReview review;
    review.id = NewUuid(), review.pull = pull, review.commit = pull.commit, review.target = pull.target, review.state = ReviewState::Working, review.when = Clock();
    review.account = app.chat.shared.accounts.InUse().Id();
    review.merge.isWanted = isToMerge, review.merge.since = review.when;
    auto place = std::make_shared<ReviewPlace>(m_folder, review.id);
    if (!place->IsMine()) return app.Notify(LogLevel::Error, "Pull Requests", "The folder of the reviews cannot be written: " + PathText(m_folder));
    bool isMine = false;
    const bool isWritten = Change([&](Json& state) {
        Json& reviews = state["reviews"];
        if (!reviews.is_object()) reviews = Json::object();
        const PullReview other = ReviewFrom(PartOf(reviews, key.c_str()));
        if (other.state == ReviewState::Working || other.isSending || other.merge.IsActive()) return; // another window was faster
        isMine = true;
        review.merge.approval = other.merge.approval, review.merge.approvedCommit = other.merge.approvedCommit, review.merge.note = other.merge.note; // it stands there still
        reviews[key] = ToJson(review);
        while (reviews.size() > kMostReviews) {
            auto oldest = reviews.begin();
            for (auto each = reviews.begin(); each != reviews.end(); ++each)
                if (NumberOf(*each, "when") < NumberOf(*oldest, "when")) oldest = each;
            reviews.erase(oldest);
        }
    });
    if (!isWritten) return app.Notify(LogLevel::Error, "Pull Requests", "The review did not start, because the editor could not write it down. Try again");
    if (isMine) BeginReview(app, key, review, std::move(place));
}

std::string Pulls::ReviewForBot(App& app, const PullRequest& pull) {
    const std::string key = pull.Key();
    if (pull.isMine) return "It is your own";
    if (const PullReview* review = ReviewOf(key); review && IsCurrent(*review, pull)) return "It has a review already";
    if (std::string why = WhyNoReview(app, key); !why.empty()) return why;
    if (std::string held = HeldReview(app); !held.empty()) return held;
    StartReview(app, pull, false);
    return m_works.contains(key) ? "" : "The review did not start";
}

void Pulls::BeginReview(App& app, const std::string& key, const PullReview& review, std::shared_ptr<ReviewPlace> place) {
    const Account* const account = app.chat.shared.accounts.Find(review.account);
    if (!account) return void(ChangeReview(key, review.id, [](PullReview& written) { written.state = ReviewState::Stopped, written.why = "The account that it used is not in the editor any more. Start it again"; }));
    if (!account->service.empty()) return void(ChangeReview(key, review.id, [](PullReview& written) { written.state = ReviewState::Stopped, written.why = "A review needs an account of Claude. Choose one in the status bar and start it again"; }));
    const Settings& settings = GetSettings();
    ClaudeStart start;
    start.program = app.chat.shared.program, start.account = account->folder;
    start.model = settings.Text("agent.model");
    if (settings.Choice("agent.effort") > 0) start.effort = settings.Text("agent.effort");
    m_works[key] = std::make_unique<ReviewWork>(m_programs, review.pull, review, std::move(place), std::move(start), account->Id());
    app.Log(LogLevel::Info, "Pull Requests", std::format("Review of {} started with the account {}", key, account->name));
}

void Pulls::StartMerge(const PullRequest& pull) {
    const std::string key = pull.Key();
    const PullReview* review = ReviewOf(key);
    if (!review || m_works.contains(key) || m_merges.contains(key)) return;
    ChangeReview(key, std::string(review->id), [&](PullReview& written) {
        if (written.state != ReviewState::Clean || !IsCurrent(written, pull) || written.merge.IsActive() || written.merge.state == MergeState::Merged) return;
        written.pull = pull, written.merge.since = Clock();
        BeginMerge(written.merge, written.unseen);
    });
    m_nextLook = 0; // TakeUpLost begins it
}

void Pulls::Stop(const std::string& key) {
    if (const auto work = m_works.find(key); work != m_works.end()) work->second->Stop();
    if (const auto work = m_merges.find(key); work != m_merges.end() && work->second->CanStop()) work->second->Stop();
}

void Pulls::EditDraft(const std::string& key, std::vector<ReviewProblem> draft) {
    const auto review = m_reviews.find(key);
    if (review == m_reviews.end() || review->second.isSending) return;
    review->second.draft = std::move(draft);
    m_unwritten.insert(key);
    m_writeAt = ImGui::GetTime() + kWritesAfter;
}

void Pulls::WriteDrafts() {
    for (const std::string& key : std::set(m_unwritten)) {
        const auto review = m_reviews.find(key);
        const std::vector<ReviewProblem> draft = review == m_reviews.end() ? std::vector<ReviewProblem>() : review->second.draft;
        if (review == m_reviews.end() || ChangeReview(key, std::string(review->second.id), [&](PullReview& written) { written.draft = draft; })) m_unwritten.erase(key);
    }
}

void Pulls::SendDraft(const PullRequest& pull) {
    const std::string key = pull.Key();
    WriteDrafts();
    const PullReview* found = ReviewOf(key);
    if (!found || found->isSending || found->draft.empty() || IsSending() || m_unwritten.contains(key)) return; // never the comments of before a change
    const std::string id = found->id;
    auto place = std::make_unique<ReviewPlace>(m_folder, id + kSends); // the folder of the review may still be on its way out
    PullReview review;
    // Written before the first one leaves, so that a window that ends in the middle never sends one twice.
    const bool isWritten = place->IsMine() && ChangeReview(key, id, [&](PullReview& written) {
        if (written.isSending || written.draft.empty()) return;
        written.isSending = true, written.sendProblem.clear(), written.pull = pull;
        review = written;
    });
    if (isWritten && review.isSending) BeginSending(key, review, std::move(place), false);
}

void Pulls::BeginSending(const std::string& key, const PullReview& review, std::unique_ptr<ReviewPlace> place, bool onlyLooks) {
    PullContent content;
    content.pull = review.pull, content.pull.commit = review.commit, content.base = review.base, content.start = review.start;
    std::vector<PullComment> comments;
    for (const ReviewProblem& each : review.draft) {
        const std::string words = each.isInDiff || !each.line ? each.text : std::format("(line {}) {}", each.line, each.text);
        comments.push_back({each.file, each.from, each.isInDiff ? each.line : 0, each.before, words});
    }
    m_sendingKey = key, m_sendingPlace = std::move(place), m_sendingUntil = 0;
    m_sending.Start([programs = m_programs, content, comments, onlyLooks] { return onlyLooks ? FindComments(programs, content, comments) : SendComments(programs, content, comments); });
}

void Pulls::TakeUpLost(App& app) {
    const auto isWaiting = [&](const std::string& key, const PullReview& review) { return (review.merge.IsActive() || IsApprovalOld(review, Find(key))) && !m_merges.contains(key); };
    std::vector<std::pair<std::string, std::string>> lost;
    for (const auto& [key, review] : m_reviews)
        if ((review.state == ReviewState::Working && !m_works.contains(key)) || (review.isSending && m_sendingKey != key) || isWaiting(key, review)) lost.emplace_back(key, review.id);
    for (const auto& [key, id] : lost) {
        const PullReview* const found = ReviewOf(key);
        if (!found || found->id != id) continue; // gone since the one before in this list
        const PullReview before = *found;
        const bool isReview = before.state == ReviewState::Working;
        if (isReview ? !app.chat.HasProgram() : before.isSending && IsSending()) continue;
        auto place = std::make_unique<ReviewPlace>(m_folder, (id.empty() ? "none" : id) + (isReview ? "" : before.isSending ? kSends : kMerging));
        if (!place->IsMine()) continue; // its window is open
        FollowFiles();                  // that window can have ended it a moment ago
        const PullReview* const now = ReviewOf(key);
        if (!now || now->id != id || now->state != before.state || now->isSending != before.isSending) continue;
        const PullReview review = *now;
        if (isReview) {
            const bool isTooMuch = review.restarts >= kMostRestarts, isLong = Clock() - review.when > kLongestClick || review.pull.commit.empty();
            const bool isWritten = ChangeReview(key, id, [&](PullReview& written) {
                ++written.restarts;
                if (isTooMuch || isLong) written.state = ReviewState::Stopped, written.why = isTooMuch ? "The editor ended each time that it worked on it. Start it again" : "The window that had it was closed. Start it again";
            });
            if (isWritten && !isTooMuch && !isLong) BeginReview(app, key, review, std::move(place));
        } else if (review.isSending) {
            BeginSending(key, review, std::move(place), true);
        } else if (isWaiting(key, review)) {
            m_merges[key] = std::make_unique<MergeWork>(m_programs, review, std::move(place), !review.merge.IsActive());
        }
    }
}

void Pulls::TellEnd(App& app, const PullRequest& pull, const std::string& state) {
    const std::string key = pull.Key();
    app.Log(LogLevel::Info, "Pull Requests", std::format("{}: {}", state, key)); // and not why, which can have words of somebody else
    const Document* front = app.ActiveDocument();
    const bool isSeen = app.host.IsFocused() && front && front->file == std::string(kPullDocument) + key;
    if (!isSeen) Say(app, state, {std::format("{}: {}\n{}#{}", state, pull.title, pull.repository.path, pull.number)}, key, true);
    Refresh(); // a commit that came meanwhile makes it old, and what was merged leaves the list
}

bool Pulls::IsThere(const std::string& key, const std::string& id) const {
    const auto review = m_reviews.find(key);
    return review != m_reviews.end() && review->second.id == id;
}

bool Pulls::KeepMerge(const std::string& key, const MergeWork& work) {
    return ChangeReview(key, work.Review(), [&](PullReview& review) {
        const PullMerge& merge = work.Result();
        if (work.OnlyTakesBack()) review.merge.approval = merge.approval, review.merge.approvedCommit = merge.approvedCommit, review.merge.note = merge.note; // the review can go on meanwhile
        else review.merge = merge;
    });
}

void Pulls::UpdateMerges(App& app, double now) {
    std::vector<std::string> done;
    for (const auto& [key, work] : m_merges) {
        if (work->Update(now, [&] { return KeepMerge(key, *work); })) done.push_back(key);
        else if (!work->CanStop()) app.host.Wake();
    }
    if (now < m_keepAt) return;
    for (const std::string& key : done) {
        if (!KeepMerge(key, *m_merges[key]) && IsThere(key, m_merges[key]->Review())) {
            m_keepAt = now + kKeepsAfter;
            return;
        }
        const std::unique_ptr<MergeWork> work = std::move(m_merges[key]);
        m_merges.erase(key);
        if (!work->OnlyTakesBack()) TellEnd(app, work->Pull(), work->Result().state == MergeState::Merged ? "Merged" : "Not merged");
    }
}

void Pulls::UpdateReviews(App& app, double now) {
    std::vector<std::string> done;
    for (const auto& [key, work] : m_works)
        if (work->Update(app, now)) done.push_back(key);
    if (now < m_keepAt) done.clear();
    for (const std::string& key : done) {
        const PullReview result = m_works[key]->Result();
        const bool isToMerge = result.state == ReviewState::Clean && result.merge.isWanted;
        const bool isWritten = ChangeReview(key, result.id, [&](PullReview& review) {
            const PullMerge merge = review.merge; // an older approval can have been taken back meanwhile
            const int restarts = review.restarts;
            review = result, review.merge = merge, review.restarts = restarts;
            if (isToMerge) BeginMerge(review.merge, review.unseen);
        });
        if (!isWritten && IsThere(key, result.id)) {
            m_keepAt = now + kKeepsAfter;
            break;
        }
        m_works.erase(key);
        if (isToMerge && result.unseen.empty()) { // told when it is merged, or why not
            m_nextLook = 0;
            continue;
        }
        const char* const state = result.state == ReviewState::Clean ? "Reviewed, clean" : result.state == ReviewState::Problems ? "Problems found" : result.state == ReviewState::Stopped ? "Review stopped" : "Review failed";
        TellEnd(app, result.pull, state);
    }
    if (m_sending.IsWorking() && !m_sendingUntil) m_sendingUntil = now + kLongestAnswer;
    std::optional<SentComments> sent = m_sending.Take();
    if (!sent && m_sending.IsWorking() && now > m_sendingUntil) m_sending.Drop(), sent = {0, "The server took too long.", true};
    if (sent) {
        const PullReview* review = ReviewOf(m_sendingKey);
        ChangeReview(m_sendingKey, review ? std::string(review->id) : "", [&](PullReview& written) {
            written.isSending = false, written.sent += static_cast<int>(sent->count);
            written.sendProblem = sent->problem.empty() ? "" : sent->isUnsure ? std::format("{} The comment may be there already. {}", sent->problem, kLookFirst) : sent->problem;
            written.draft.erase(written.draft.begin(), written.draft.begin() + static_cast<std::ptrdiff_t>(std::min(sent->count, written.draft.size())));
        });
        app.Log(sent->problem.empty() ? LogLevel::Info : LogLevel::Warning, "Pull Requests", std::format("{} comments sent to {}", sent->count, m_sendingKey));
        m_sendingKey.clear(), m_sendingPlace.reset();
    }
    if (m_sending.IsWorking()) app.host.Wake();
    if (!m_unwritten.empty() && now > m_writeAt) WriteDrafts(), m_writeAt = now + kKeepsAfter;
}

// ─── The servers ────────────────────────────────────────────────────────────

void Pulls::TakeNews(App& app, ForgeNews news, double now) {
    // What a repository had stays on the screen while its server does not answer.
    for (const PullRequest& pull : m_pulls)
        if (news.problems.contains(pull.repository.Key())) news.pulls.push_back(pull);
    std::erase_if(news.pulls, [&](const PullRequest& pull) { return !IsChosen(pull.repository); });

    std::vector<std::string> fresh;
    Change([&](Json& state) {
        std::set<std::string> looked = SetOf(PartOf(state, "looked")), told = SetOf(PartOf(state, "told")), seen = SetOf(PartOf(state, "seen"));
        for (const ForgeRepository& repository : news.repositories) {
            if (!IsChosen(repository) || news.problems.contains(repository.Key())) continue;
            std::set<std::string> open;
            for (const PullRequest& pull : news.pulls)
                if (pull.repository == repository) open.insert(pull.Key());
            const auto isGone = [&](const std::string& key) { return key.starts_with(repository.Key() + "#") && !open.contains(key); };
            if (open.size() < kMostOfRepository) std::erase_if(told, isGone), std::erase_if(seen, isGone);
            const bool isKnown = !looked.insert(repository.Key()).second;
            for (const std::string& key : open)
                if (told.insert(key).second && isKnown) fresh.push_back(key);
        }
        // What was reviewed with problems is told again when somebody sent more, and once.
        if (state.contains("reviews") && state["reviews"].is_object())
            for (const PullRequest& pull : news.pulls)
                if (const auto review = state["reviews"].find(pull.Key()); review != state["reviews"].end() && HasProblems(*review) && TextOf(*review, "commit") != pull.commit) {
                    (*review)["isAnswered"] = true;
                    if (!std::ranges::contains(fresh, pull.Key())) fresh.push_back(pull.Key());
                }
        state["looked"] = looked, state["told"] = told, state["seen"] = seen;
    });

    const auto shape = [](const std::vector<PullRequest>& pulls) {
        Json list = Json::array();
        for (const PullRequest& pull : pulls) list.push_back(ToJson(pull));
        return list;
    };
    const Json pulls = shape(news.pulls);
    if (pulls != shape(m_pulls)) m_lastChange = now;
    const bool isFailure = !m_chosen.empty() && news.problems.size() >= m_chosen.size();
    m_wait = isFailure ? std::clamp(m_wait * 2, kOften, kMostAfterFailure) : now - m_lastChange < kStaysLively ? kOften : kSeldom;
    m_nextAsk = now + std::max(m_wait, static_cast<double>(news.restsUntil - Clock()));
    if (news.repositories != m_chosen) m_nextAsk = now; // the person chose others meanwhile
    if (m_problems.empty() && !news.problems.empty()) app.Log(LogLevel::Warning, "Pull Requests", std::format("{} of {} repositories could not be read. The list says why", news.problems.size(), m_chosen.size()));

    Json read = Json::array(), unread = Json::array();
    for (const ForgeRepository& repository : news.repositories) (news.problems.contains(repository.Key()) ? unread : read).push_back(repository.Key());
    const Json list = {{"asked", Clock()}, {"pulls", pulls}, {"problems", news.problems}, {"read", read}, {"unread", unread}, {"news", fresh.empty() ? m_news : fresh}, {"newsNumber", m_newsNumber + !fresh.empty()}};
    TakeList(list);
    if (!m_folder.empty()) WriteWhole(m_folder / kListFile, JsonText(list)), m_listTime = TimeOf(m_folder / kListFile);
}

void Pulls::Tell(App& app, const std::vector<std::string>& keys) {
    std::vector<std::string> texts;
    for (const std::string& key : keys)
        if (const PullRequest* pull = Find(key)) {
            const bool isAnswer = FlagOf(PartOf(PartOf(m_state, "reviews"), key.c_str()), "isAnswered");
            texts.push_back(std::format("{}{}\n{}#{} by {}", isAnswer ? "New commit: " : "", pull->title, pull->repository.path, pull->number, pull->author));
        }
    if (texts.empty()) return;
    const size_t count = texts.size();
    if (count > kToldOneByOne) texts = {std::format("{} pull requests wait for you", count)};
    Say(app, count == 1 ? "A pull request waits for you" : std::format("{} pull requests wait for you", count), texts, keys.size() == 1 ? keys.front() : "", m_turn || m_folder.empty());
    app.Log(LogLevel::Info, "Pull Requests", std::format("{} new", keys.size()));
}

void Pulls::Say(App& app, const std::string& title, const std::vector<std::string>& texts, const std::string& key, bool isBySystem) {
    m_said = texts;
    if (app.host.IsFocused()) { // not in the log, which never has a text of somebody else
        for (const std::string& text : texts) app.toasts.push_back({LogLevel::Info, text, static_cast<float>(GetSettings().Number("messages.seconds"))});
    } else if (isBySystem && !IsEditorInFront()) {
        m_noticed = key;
        m_notice->Show(title, texts.size() == 1 ? texts.front() : texts.front() + "\n\u2026");
    }
}

void Pulls::Update(App& app, double now) {
    if (m_programs.isOff) return;
    if (now >= m_nextLook) {
        m_nextLook = now + kLookEvery;
        FollowFiles();
        TakeUpLost(app);
        if (!m_turn && !m_folder.empty() && !m_chosen.empty())
            if (auto turn = std::make_unique<FileTurn>(m_folder / "asks", 0); turn->IsMine()) m_turn = std::move(turn);
    }
    if (std::optional<ForgeNews> news = m_asking.Take()) {
        TakeNews(app, std::move(*news), now);
    } else if (m_asking.IsWorking() && now > m_giveUp) {
        m_asking.Drop();
        ForgeNews none;
        none.repositories = m_chosen;
        for (const ForgeRepository& repository : m_chosen) none.problems[repository.Key()] = "The server took too long";
        TakeNews(app, std::move(none), now);
    }
    if ((m_turn || m_folder.empty()) && !m_chosen.empty() && !m_asking.IsWorking() && (now >= m_nextAsk || m_wanted != m_askedFor)) {
        m_giveUp = now + kLongestAnswer;
        m_askedFor = m_wanted;
        ++m_rounds;
        m_asking.Start([programs = m_programs, chosen = m_chosen] { return ReadPulls(programs, chosen); });
    }
    UpdateReviews(app, now);
    UpdateMerges(app, now);
    if (m_told != m_newsNumber) m_told = m_newsNumber, Tell(app, m_news);
    if (m_notice->WasPressed()) {
        if (void* window = ImGui::GetMainViewport()->PlatformHandleRaw) {
            if (IsIconic(static_cast<HWND>(window))) ShowWindow(static_cast<HWND>(window), SW_RESTORE);
            SetForegroundWindow(static_cast<HWND>(window));
        }
        app.ShowSide(SideView::Pulls);
        if (Find(m_noticed)) app.OpenDocument(std::string(kPullDocument) + m_noticed);
    }
}

} // namespace next
