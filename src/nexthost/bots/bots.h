#pragma once
#include "nexthost/bots/bot.h"
#include "nexthost/bots/pull_watch.h"
#include "nexthost/part.h"
#include <deque>
#include <map>

namespace next {

/// The part of the host that does by itself what the person wrote down: when a turn ends, when it fails, at a time, or when
/// something happens to a pull request. A bot sends words to a conversation, or has the editor review what somebody else wrote. It
/// answers no question, and nothing that came from outside is in its words.
/// See docs/specs/bots.md.
class Bots : public HostPart {
public:
    std::vector<HostOperation> Operations() override;
    void Open(HostBase& host) override;
    void TakeEvent(HostBase& host, const HostEvent& event) override;
    void Update(HostBase& host) override;
    void Describe(Json& status) const override;

private:
    /// A bot that waits until the conversation rests.
    struct Due {
        std::string bot;
        unsigned long process = 0;
        /// Empty for a new conversation.
        std::string session;
        double since = 0;
        /// When the conversation was first seen at rest. 0 while it was not.
        double restsSince = 0;
        /// What happened to which pull request, empty for the other bots.
        std::optional<PullNews> pull = {};
    };

    std::optional<Json> GiveState(HostBase& host, HostCall& call);
    std::optional<Json> SaveBot(HostBase& host, HostCall& call);
    std::optional<Json> RemoveBot(HostBase& host, HostCall& call);

    bool IsOn(const HostBase& host) const;
    void LookAtTime(const HostBase& host);
    void LookAtPulls();
    /// For a pull request, whose project may open a moment later.
    bool AdvancePull(HostBase& host, const Bot& bot, const Due& due);
    /// If the limit of the hour has room. Counts it then.
    bool MaySend(const HostBase& host, BotDeed& deed);
    /// True when it is done, or will not be done any more.
    bool Advance(HostBase& host, Due& due);
    void Send(HostBase& host, const Bot& bot, const Due& due, const HostWindow& window, const std::string& title);
    void Note(BotDeed deed);
    void Write();

    std::filesystem::path m_file;
    std::vector<Bot> m_bots;
    std::deque<BotDeed> m_deeds;
    std::vector<Due> m_due;
    /// How often in a row a conversation was sent on after a failure.
    std::map<std::string, int> m_tries;
    /// Times of the messages of the last hour.
    std::deque<double> m_sent;
    /// The last minute that was looked at, in minutes since 1970, so that each one counts once.
    int64_t m_minute = 0;
    std::string m_problem;
    PullWatch m_pulls;
    double m_nextPulls = 0;
};

} // namespace next
