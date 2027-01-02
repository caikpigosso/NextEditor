#include "agent/relay.h"
#include "app/app.h"
#include "platform/files.h"
#include "remote/host_asks.h"
#include <algorithm>
#include <charconv>
#include <stdexcept>

/// How a message of a bot arrives in a window, and how an agent proposes a bot. See docs/specs/bots.md.
namespace next {
namespace {

std::optional<Json> TakeBot(App& app, RemoteCall& call) {
    CheckHost(app, call);
    const std::string bot = call.Get<std::string>("bot", ""), text = call.Get<std::string>("text", "");
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) throw std::runtime_error("The bot has no words");
    const bool isNew = call.Get<bool>("isNew", false);
    const Conversation& now = isNew ? app.chat.Active() : Asked(app, call);
    if (app.chat.MustAskTrust(now)) {
        app.chat.AskTrust("The bot \"" + bot + "\" wants to write to an agent here.");
        throw std::runtime_error("That window asks first if you trust its folder");
    }
    if (!isNew && now.IsWorking()) throw std::runtime_error("That conversation is at work again");
    Conversation& tab = isNew ? app.chat.AddQuiet() : Asked(app, call);
    Json taken;
    try {
        taken = app.chat.TakeBot(app, tab, bot, text);
        if (const std::string title = call.Get<std::string>("title", bot); isNew) tab.Rename(title), taken["conversation"] = title;
    } catch (...) {
        if (isNew) app.chat.Close(tab);
        throw;
    }
    app.Log(LogLevel::Info, "Host", "A bot wrote to a conversation");
    return taken;
}

/// The list of this window can be a moment older than the one that the host read.
std::optional<Json> ReviewPull(App& app, RemoteCall& call) {
    constexpr double kLongestWait = 10;
    CheckHost(app, call);
    const PullRequest* pull = app.pulls.Find(call.Get<std::string>("key", ""));
    if (!pull || pull->commit != call.Get<std::string>("commit", "")) {
        if (call.seconds < kLongestWait) return std::nullopt;
        throw std::runtime_error("It changed meanwhile, or is closed");
    }
    if (const std::string why = app.pulls.ReviewForBot(app, *pull); !why.empty()) throw std::runtime_error(why);
    return Json::object();
}

/// Minutes since midnight of "08:30".
int MinuteOf(const std::string& time) {
    int hour = -1, minute = -1;
    const char* const end = time.data() + time.size();
    const auto [colon, problem] = std::from_chars(time.data(), end, hour);
    if (problem == std::errc() && colon != end && *colon == ':' && std::from_chars(colon + 1, end, minute).ptr == end && hour >= 0 && hour < 24 && minute >= 0 && minute < 60) return hour * 60 + minute;
    throw std::runtime_error("The time has to be like 08:30");
}

/// An agent writes the bot, and only the person saves it or turns it on.
std::optional<Json> ProposeBot(App& app, RemoteCall& call) {
    constexpr size_t kLongestName = 40, kLongestText = 4000; // as the host takes them
    const std::string name = call.Get<std::string>("name", ""), text = call.Get<std::string>("text", ""), when = call.Get<std::string>("when", "");
    const bool isReview = when == "pull" && call.Get<std::string>("moment", "checks") == "new"; // the editor has the words for it
    if (name.empty() || name.size() > kLongestName || (!isReview && text.find_first_not_of(" \t\r\n") == std::string::npos) || text.size() > kLongestText) throw std::runtime_error("A bot needs a name of at most 40 letters and words of at most 4000");
    if (when != "ended" && when != "failed" && when != "time" && when != "pull") throw std::runtime_error("'when' is ended, failed, time or pull");
    const std::string moment = call.Get<std::string>("moment", "checks"), repository = call.Get<std::string>("repository", "");
    if (moment != "checks" && moment != "changes" && moment != "new") throw std::runtime_error("'moment' is checks, changes or new");
    if (!repository.empty() && std::ranges::find(app.pulls.Chosen(), repository, &ForgeRepository::Key) == app.pulls.Chosen().end()) throw std::runtime_error("The person did not choose that repository in Pull Requests. Ask them to choose it there first");
    const bool isTime = when == "time", isEverywhere = !isTime && call.Get<bool>("everyProject", false);
    const Json bot = {{"id", ""}, {"name", name}, {"text", text}, {"when", when}, {"isOn", true}, {"folder", isEverywhere ? "" : PathText(app.folder)}, {"isNew", call.Get<bool>("isNew", false)}, {"longerThan", std::clamp(call.Get<int>("minutes", 2), 0, 30) * 60}, {"minute", isTime ? MinuteOf(call.Get<std::string>("time", "")) : 0}, {"isWorkday", call.Get<bool>("isWorkday", false)}, {"moment", moment}, {"repository", repository}};
    if (!app.bots.Propose(bot)) throw std::runtime_error("The person has a bot open in that window now. Try again later");
    return Json{{"isSaved", false}, {"next", "The person reads it in the window that is open now and presses Save. Only the person can, so do not say that it works already"}};
}

} // namespace

std::vector<RemoteOperation> BotOperations() {
    return {
        {"propose_bot", "Writes a bot for the person, which sends these words to an agent by itself when an agent finishes a turn ('ended', of at least 'minutes'), when one fails ('failed'), at a time of day ('time', as 08:30), or when something happens to a pull request of GitHub or a merge request of GitLab ('pull'): with the 'moment' checks or changes when the checks of one of the person fail or somebody asks for changes in it, and with new when somebody else opens one, which the editor then reviews itself. Opens the window where the person reads, changes and saves it: only the person can. Each time it works costs tokens. Use it when the person asks for something to happen by itself.", R"({"name": {"type": "string"}, "text": {"type": "string", "description": "What it says to the agent"}, "when": {"type": "string", "enum": ["ended", "failed", "time", "pull"]}, "moment": {"type": "string", "enum": ["checks", "changes", "new"]}, "repository": {"type": "string", "description": "As github.com/owner/name"}, "minutes": {"type": "integer"}, "time": {"type": "string"}, "isWorkday": {"type": "boolean", "description": "Only Monday to Friday"}, "isNew": {"type": "boolean", "description": "In a new conversation, which knows nothing of this one"}, "everyProject": {"type": "boolean"}})", {"name", "when"}, RemoteEffect::Changes, ProposeBot},
        {"take_bot", "What a bot of the person sends to a conversation, or to a new one.", R"({"session": {"type": "string"}, "isNew": {"type": "boolean"}, "bot": {"type": "string"}, "title": {"type": "string"}, "text": {"type": "string"}})", {"bot", "text"}, RemoteEffect::Changes, TakeBot, true},
        {"review_pull", "A bot of the person has the editor review a pull request of somebody else. Nothing is approved, merged or sent.", R"({"key": {"type": "string"}, "commit": {"type": "string"}})", {"key", "commit"}, RemoteEffect::Changes, ReviewPull, true},
    };
}

} // namespace next
