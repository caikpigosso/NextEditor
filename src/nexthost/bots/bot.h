#pragma once
#include "platform/json_text.h"
#include <cstdint>
#include <string>
#include <vector>

namespace next {

/// What can happen to a pull request: to one of the person the first two, and to one of somebody else the last.
enum class PullMoment { Checks, Changes, New };

/// What the person wants done by itself when something happens. See docs/specs/bots.md.
struct Bot {
    enum class When { Ended, Failed, Time, Pull };

    std::string id;
    std::string name;
    bool isOn = false;
    When when = When::Ended;
    /// Only in the window of this folder. Empty is any, but not for a time and a pull request of the person,
    /// which need one.
    std::string folder;
    /// In a new conversation, and not in the one where it happened.
    bool isNew = false;
    /// What it sends.
    std::string text;
    /// Ended: only after a turn of at least this many seconds, so that a short answer costs nothing more.
    int longerThan = 120;
    /// Time: minutes after midnight, on this computer.
    int minute = 8 * 60;
    /// Time: not on Saturday and Sunday.
    bool isWorkday = false;
    /// Pull: what happened, and where, such as "github.com/owner/name". Empty is every one that the person chose.
    PullMoment moment = PullMoment::Checks;
    std::string repository = {};

    /// The editor reviews it without tools, on its page, and no agent gets words.
    bool IsReview() const { return when == When::Pull && moment == PullMoment::New; }
};

/// Something that a bot did, or why it did not.
struct BotDeed {
    int64_t time = 0;
    std::string bot;
    std::string project;
    std::string title;
    /// Empty when it sent its words.
    std::string problem;
};

/// Throws with what the person can correct.
Bot BotFrom(const Json& json);
Json ToJson(const Bot& bot);
Json ToJson(const BotDeed& deed);
/// Those that are there from the start, all off.
std::vector<Bot> FirstBots();

} // namespace next
