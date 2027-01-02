#include "nexthost/bots/bot.h"
#include "agent/claude_link.h"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace next {
namespace {

constexpr std::array<const char*, 4> kWhen = {"ended", "failed", "time", "pull"};
constexpr std::array<const char*, 3> kMoments = {"checks", "changes", "new"};
constexpr size_t kLongestName = 40, kLongestText = 4000;
constexpr int kMinutesOfDay = 24 * 60, kLongestTurn = 3600;

bool IsBlank(const std::string& text) { return text.find_first_not_of(" \t\r\n") == std::string::npos; }

} // namespace

Bot BotFrom(const Json& json) {
    Bot bot{.id = TextOf(json, "id"), .name = TextOf(json, "name"), .isOn = FlagOf(json, "isOn"), .when = {}, .folder = TextOf(json, "folder"), .isNew = FlagOf(json, "isNew"), .text = TextOf(json, "text"), .isWorkday = FlagOf(json, "isWorkday"), .moment = {}, .repository = {}};
    const auto when = std::ranges::find(kWhen, TextOf(json, "when"));
    if (when == kWhen.end()) throw std::runtime_error("The bot does not say when it works");
    bot.when = static_cast<Bot::When>(when - kWhen.begin());
    if (bot.when == Bot::When::Pull) {
        const auto moment = std::ranges::find(kMoments, TextOf(json, "moment"));
        if (moment == kMoments.end()) throw std::runtime_error("The bot does not say what has to happen to the pull request");
        bot.moment = static_cast<PullMoment>(moment - kMoments.begin()), bot.repository = TextOf(json, "repository");
    }
    bot.longerThan = std::clamp(static_cast<int>(NumberOf(json, "longerThan")), 0, kLongestTurn);
    bot.minute = std::clamp(static_cast<int>(NumberOf(json, "minute")), 0, kMinutesOfDay - 1);
    if (IsBlank(bot.name) || bot.name.size() > kLongestName) throw std::runtime_error("Give the bot a name of at most 40 letters");
    if (bot.IsReview()) bot.text.clear(), bot.folder.clear();
    else if (IsBlank(bot.text)) throw std::runtime_error("Write what the bot says to the agent");
    if (bot.text.size() > kLongestText) throw std::runtime_error("What the bot says is too long");
    if (bot.when == Bot::When::Time) {
        if (bot.folder.empty()) throw std::runtime_error("A bot with a time needs a project");
        bot.isNew = true; // nobody knows what the open one is about at that time
    }
    if (bot.when == Bot::When::Pull && !bot.IsReview()) {
        if (bot.folder.empty()) throw std::runtime_error("Choose the project where the agent works on your pull request");
        if (bot.repository.empty()) throw std::runtime_error("Choose the repository of that project");
        bot.isNew = true; // the open conversation is about something else
    }
    return bot;
}

Json ToJson(const Bot& bot) {
    return {{"id", bot.id}, {"name", bot.name}, {"isOn", bot.isOn}, {"when", kWhen[static_cast<size_t>(bot.when)]}, {"folder", bot.folder}, {"isNew", bot.isNew}, {"text", bot.text}, {"longerThan", bot.longerThan}, {"minute", bot.minute}, {"isWorkday", bot.isWorkday}, {"moment", kMoments[static_cast<size_t>(bot.moment)]}, {"repository", bot.repository}};
}

Json ToJson(const BotDeed& deed) { return {{"time", deed.time}, {"bot", deed.bot}, {"project", deed.project}, {"title", deed.title}, {"problem", deed.problem}}; }

std::vector<Bot> FirstBots() {
    Bot reviewer{.id = "reviewer", .name = "Reviewer", .folder = {}, .text = "If you changed no file in your last turn, only say \"Nothing to review\".\n\nElse start one agent that did not see this conversation, and let it review what you changed: real bugs, cases that are missing, and what was asked and is not done. Correct only what it can prove, and say in a few lines what you corrected."};
    Bot again{.id = "again", .name = "Try again", .when = Bot::When::Failed, .folder = {}, .text = "The last turn ended with a failure before it was done. Look at what is done already, and go on from there. If the same thing fails again, stop and say why."};
    return {std::move(reviewer), std::move(again)};
}

} // namespace next
