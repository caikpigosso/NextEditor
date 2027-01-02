#pragma once
#include "platform/files.h"
#include "platform/later.h"
#include "pulls/forge.h"
#include "pulls/merge.h"
#include "pulls/review.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace next {

class App;
class Notice;

/// Start of the name of the tab of a pull request, before its key.
inline constexpr std::string_view kPullDocument = "pull:";
/// Name of the tab where the person chooses the repositories.
inline constexpr std::string_view kRepositoriesDocument = "Repositories";

/// The pull requests of the repositories that the person chose. One window asks the servers for all of them, and the others
/// read what it wrote.
class Pulls {
public:
    Pulls();
    ~Pulls();
    /// `store` is the folder of what the editor remembers, empty for none.
    void Open(const std::filesystem::path& store, ForgePrograms programs);
    /// Asks when it is time, and tells what is new. Call once per frame.
    void Update(App& app, double now);
    const ForgePrograms& Programs() const { return m_programs; }

    const std::vector<ForgeRepository>& Chosen() const { return m_chosen; }
    bool IsChosen(const ForgeRepository& repository) const;
    void Choose(const ForgeRepository& repository, bool isChosen);

    /// Those of the chosen repositories, as the servers told them last.
    const std::vector<PullRequest>& List() const { return m_pulls; }
    const std::map<std::string, std::string>& Problems() const { return m_problems; }
    const PullRequest* Find(std::string_view key) const;
    /// The person did not open its page yet.
    bool IsNew(const PullRequest& pull) const { return !m_seen.contains(pull.Key()); }
    size_t NewCount() const;
    void MarkSeen(const PullRequest& pull);

    // ─── The review ──────────────────────────────────────────────────────
    // One click of the person starts it, on the commit that is on the screen. The editor never starts one by itself,
    // and a bot that the person turned on for it starts one that cannot approve or merge.
    /// What is known about it, null when nobody asked for one.
    const PullReview* ReviewOf(const std::string& key) const;
    /// It is about the commit and the target branch of now.
    static bool IsCurrent(const PullReview& review, const PullRequest& pull) { return review.commit == pull.commit && review.target == pull.target; }
    /// Why it cannot start, for people. Empty when it can.
    std::string WhyNoReview(const App& app, const std::string& key) const;
    /// Why the account that would pay for a review may not now, empty when it may. A merge alone asks no model, so it goes on.
    static std::string HeldReview(const App& app);
    /// With `isToMerge` a clean one goes on with the approval and the merge. Only after a click for exactly this.
    void StartReview(App& app, const PullRequest& pull, bool isToMerge);
    /// A review only, of one that somebody else wrote. Why there is none, empty when it began.
    std::string ReviewForBot(App& app, const PullRequest& pull);
    /// Approves and merges the commit whose review was clean. Only after a click for exactly this.
    void StartMerge(const PullRequest& pull);
    /// Ends the review of this window, or its merge while it still waits.
    void Stop(const std::string& key);
    /// What the review of this window does now, null when it has none.
    const std::string* StepOf(const std::string& key) const;
    /// What this window does to merge it, null when it does nothing.
    const MergeWork* MergeOf(const std::string& key) const;
    /// The person changed the comments. They are written a moment later.
    void EditDraft(const std::string& key, std::vector<ReviewProblem> draft);
    /// Sends the comments in the name of the person, on the commit that was reviewed. Only after a click for exactly this.
    void SendDraft(const PullRequest& pull);
    bool IsSending() const { return m_sending.IsWorking(); }

    /// Asks the servers now, whichever window does it.
    void Refresh();
    bool IsAsking() const { return m_asking.IsWorking(); }
    /// When the servers answered last, in seconds since 1970. 0 is never.
    int64_t Asked() const { return m_asked; }
    /// What the tab of one reads.
    std::string TabTitle(std::string_view document) const;
    /// For the checks, as JSON.
    std::string State() const;

private:
    /// Reads the choices, changes them and writes them, while no other window does the same. False when they could not be written, and
    /// nothing changed when another window had the file for too long.
    bool Change(const std::function<void(Json&)>& change);
    void TakeState(const Json& state);
    void TakeList(const Json& list);
    /// Reads the files again when another window wrote them. Returns true when the list is a newer one.
    bool FollowFiles();
    void TakeNews(App& app, ForgeNews news, double now);
    void Tell(App& app, const std::vector<std::string>& keys);
    /// Over the window in front, or by Windows when none of the editor is and `isBySystem`. `key` is the one that a click on it opens.
    void Say(App& app, const std::string& title, const std::vector<std::string>& texts, const std::string& key, bool isBySystem);
    /// False when it is another review by now, or when it could not be written.
    bool ChangeReview(const std::string& key, const std::string& id, const std::function<void(PullReview&)>& change);
    void UpdateReviews(App& app, double now);
    void UpdateMerges(App& app, double now);
    /// It is this review still, and not a newer one.
    bool IsThere(const std::string& key, const std::string& id) const;
    bool KeepMerge(const std::string& key, const MergeWork& work);
    void BeginReview(App& app, const std::string& key, const PullReview& review, std::shared_ptr<ReviewPlace> place);
    /// Sends the draft, or only looks which of it are there already. The review says that they are on their way before this begins.
    void BeginSending(const std::string& key, const PullReview& review, std::unique_ptr<ReviewPlace> place, bool onlyLooks);
    /// Goes on with what a window that is gone left in the middle, and takes back approvals for a commit that is not the last one.
    void TakeUpLost(App& app);
    void TellEnd(App& app, const PullRequest& pull, const std::string& state);
    void WriteDrafts();

    ForgePrograms m_programs;
    std::filesystem::path m_folder;
    std::filesystem::file_time_type m_stateTime;
    std::filesystem::file_time_type m_listTime;
    /// Held by the one window that asks.
    std::unique_ptr<FileTurn> m_turn;
    Later<ForgeNews> m_asking;
    std::unique_ptr<Notice> m_notice;

    /// The pull request that the last notice of Windows is about, empty for more than one.
    std::string m_noticed;

    std::map<std::string, std::unique_ptr<ReviewWork>> m_works;
    std::map<std::string, std::unique_ptr<MergeWork>> m_merges;
    /// Drafts that the person changed and that are not written yet.
    std::set<std::string> m_unwritten;
    double m_writeAt = 0;
    /// When a result that could not be written is written again. Until then its work stays, so that no other window goes on with it.
    double m_keepAt = 0;
    Later<SentComments> m_sending;
    std::string m_sendingKey;
    std::unique_ptr<ReviewPlace> m_sendingPlace;
    double m_sendingUntil = 0;

    // What the files have.
    std::map<std::string, PullReview> m_reviews;
    Json m_state = Json::object();
    std::vector<ForgeRepository> m_chosen;
    std::set<std::string> m_seen;
    /// Goes up when the person wants to know now, in any window.
    int64_t m_wanted = 0;
    std::vector<PullRequest> m_pulls;
    std::map<std::string, std::string> m_problems;
    std::vector<std::string> m_news;
    int64_t m_newsNumber = 0;
    int64_t m_told = 0;
    int64_t m_asked = 0;
    /// What the person was told last, for the checks.
    std::vector<std::string> m_said;

    /// The one of m_wanted that was asked for last.
    int64_t m_askedFor = 0;
    /// How many times this window asked the servers. A check waits for the next one, which can begin and end between two looks.
    int m_rounds = 0;
    double m_nextLook = 0;
    double m_nextAsk = 0;
    double m_giveUp = 0;
    double m_lastChange = 0;
    double m_wait = 0;
};

} // namespace next
