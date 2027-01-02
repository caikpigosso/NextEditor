#include "bots_page/bots_page.h"
#include "agent/claude_link.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/files.h"
#include "pulls/pulls.h"
#include "services_page/key_import.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <array>
#include <ctime>
#include <format>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <utility>

namespace next {
namespace {

constexpr const char* kTitle = "Bots";
constexpr double kLookEvery = 1;
constexpr std::array<const char*, 4> kWhen = {"ended", "failed", "time", "pull"};
constexpr std::array<const char*, 4> kWhenNames = {"An agent finishes", "An agent fails", "At a time of day", "A pull request (GitHub) or merge request (GitLab)"};
constexpr int kPull = 3, kNew = 2;
constexpr std::array<const char*, 3> kMoments = {"checks", "changes", "new"};
constexpr std::array<const char*, 3> kMomentNames = {"The checks of mine fail", "Somebody asks for changes in mine", "Somebody else opens one"};
/// What the person can begin with.
constexpr std::array<const char*, 2> kFirstWords = {
    "The checks of my pull request failed. Look at why, with gh or glab, and correct the cause in this project. If its branch is not the one that is open here, work in a git worktree of it. Run the tests that failed. Commit, but do not push, and tell me in a few lines what was wrong.",
    "Somebody asked for changes in my pull request. Read the comments with gh or glab, and do what is right. If its branch is not the one that is open here, work in a git worktree of it. Commit, but do not push and answer nobody there. Tell me what you did and where you do not agree."};
constexpr size_t kShownDeeds = 6;
/// A window that came by itself takes no press that was meant for what was there before.
constexpr double kRestsFor = 1;

void Wrapped(const std::string& text, ImU32 tint = color::kText) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void Gap() { ImGui::Dummy({0, Px(4)}); }

void Strong(const char* text) {
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

/// A field with its name above it.
void Field(const char* name) {
    Gap();
    Muted(name);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

std::string Clock(int64_t time) {
    const std::time_t value = time;
    std::tm local{};
    localtime_s(&local, &value);
    return std::format("{:02}-{:02} {:02}:{:02}", local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
}

} // namespace

bool BotsPage::MayPress() const { return !IsAgentInput() && !isDriven; }

bool BotsPage::TakePress(const std::string& number) {
    if (number.empty() || number != m_said->press) return false;
    m_said->press.clear();
    return true;
}

void BotsPage::Look(App& app) {
    if (m_said->isLooking || ImGui::GetTime() < m_nextLook) return;
    m_nextLook = ImGui::GetTime() + kLookEvery, m_said->isLooking = true;
    app.link.Ask("bots.state", Json::object(), [said = m_said](const Json& state, const std::string& problem) {
        said->isLooking = false;
        said->state = problem.empty() ? state : Json();
    });
}

void BotsPage::Press(App& app, const char* method, Json parameters) {
    if (!MayPress()) return;
    m_said->press = NewPress(), m_said->isWaiting = true, m_said->problem.clear();
    parameters["press"] = m_said->press;
    app.link.Ask(method, std::move(parameters), [this, said = m_said](const Json&, const std::string& problem) {
        said->press.clear(), said->isWaiting = false, said->problem = problem, said->isDone = problem.empty();
        m_nextLook = 0;
    });
}

BotsPage::Form BotsPage::FormOf(const Json& bot) {
    Form form{.id = TextOf(bot, "id"), .name = TextOf(bot, "name"), .folder = TextOf(bot, "folder"), .text = TextOf(bot, "text"), .isOn = FlagOf(bot, "isOn"), .isNew = FlagOf(bot, "isNew"), .isWorkday = FlagOf(bot, "isWorkday")};
    form.when = static_cast<int>(std::max<std::ptrdiff_t>(0, std::ranges::find(kWhen, TextOf(bot, "when")) - kWhen.begin())) % static_cast<int>(kWhen.size());
    form.moment = static_cast<int>(std::ranges::find(kMoments, TextOf(bot, "moment")) - kMoments.begin()) % static_cast<int>(kMoments.size()), form.repository = TextOf(bot, "repository");
    form.minutes = static_cast<int>(NumberOf(bot, "longerThan")) / 60;
    form.hour = static_cast<int>(NumberOf(bot, "minute")) / 60, form.minute = static_cast<int>(NumberOf(bot, "minute")) % 60;
    return form;
}

Json BotsPage::BotOf(const Form& form) {
    return {{"id", form.id}, {"name", form.name}, {"folder", form.folder}, {"text", form.text}, {"isOn", form.isOn}, {"isNew", form.isNew}, {"isWorkday", form.isWorkday}, {"when", kWhen[static_cast<size_t>(form.when)]}, {"longerThan", form.minutes * 60}, {"minute", form.hour * 60 + form.minute}, {"moment", kMoments[static_cast<size_t>(form.moment)]}, {"repository", form.repository}};
}

bool BotsPage::Propose(const Json& bot) {
    if (m_form) return false;
    m_form = FormOf(bot), m_form->proposed = ImGui::GetTime(), m_said->problem.clear();
    m_opens = true;
    return true;
}

void BotsPage::TurnOn() {
    GetSettings().layers.editor["host.enabled"] = true;
    GetSettings().layers.editor["bots.enabled"] = true;
    m_nextLook = 0;
}

std::string BotsPage::ProjectName(const std::string& folder) const { return folder.empty() ? "any project" : PathText(PathFrom(folder).filename()); }

void BotsPage::DrawBot(App& app, const Json& bot) {
    const Form form = FormOf(bot);
    ImGui::PushID(form.id.c_str());
    bool isOn = form.isOn;
    if (Checkbox(form.name.c_str(), &isOn)) {
        Json changed = bot;
        changed["isOn"] = isOn;
        Press(app, "bots.save", {{"bot", std::move(changed)}});
    }
    ImGui::SameLine();
    AlignRight(2 * ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
    if (IconButton("edit", icon::kPencil, ("Change " + form.name).c_str())) m_form = form, m_said->problem.clear();
    ImGui::SameLine();
    if (IconButton("remove", icon::kTrash2, ("Remove " + form.name).c_str())) Press(app, "bots.remove", {{"id", form.id}});
    const std::string when = form.when == 0   ? form.minutes ? std::format("When an agent finishes a turn of {} min or more", form.minutes) : "When an agent finishes"
                             : form.when == 1 ? "When an agent fails, at most 2 times in a row"
                             : form.when == kPull
                                 ? std::array{"When the checks of a pull request of yours fail", "When somebody asks for changes in a pull request of yours", "Reviews each pull request that somebody else opens"}[static_cast<size_t>(form.moment)]
                                              : std::format("{} at {:02}:{:02}", form.isWorkday ? "Monday to Friday" : "Every day", form.hour, form.minute);
    const std::string place = form.when != kPull ? ProjectName(form.folder) : form.repository.empty() ? "every repository that you chose" : form.repository;
    Wrapped(std::format("{}, in {}{}", when, place, form.isNew && form.when < 2 ? ", in a new conversation" : ""), color::kMuted);
    Gap();
    ImGui::PopID();
}

void BotsPage::DrawDeeds() const {
    const Json& deeds = PartOf(m_said->state, "deeds");
    if (!deeds.is_array() || deeds.empty()) return;
    Gap();
    Strong("What they did");
    for (size_t i = 0; i < std::min(deeds.size(), kShownDeeds); ++i) {
        const std::string problem = TextOf(deeds[i], "problem"), title = TextOf(deeds[i], "title");
        const std::string line = std::format("{}  {} in {}{}", Clock(static_cast<int64_t>(NumberOf(deeds[i], "time"))), TextOf(deeds[i], "bot"), TextOf(deeds[i], "project"), title.empty() ? "" : ": " + title);
        Wrapped(problem.empty() ? line : line + ". Not sent: " + problem, problem.empty() ? color::kMuted : color::kGold);
    }
}

void BotsPage::DrawList(App& app, bool isOn) {
    Wrapped("A bot writes to an agent for you when something happens, also to your pull requests. Each message is one turn of that agent, so it costs tokens. A bot never answers a question or approves a command.", color::kMuted);
    Gap();
    if (!isOn && TextButton(icon::kPower, "Turn bots on", true) && MayPress()) TurnOn();
    if (isOn && TextButton(icon::kPause, "Stop all bots") && MayPress()) GetSettings().layers.editor["bots.enabled"] = false;
    if (!m_said->state.is_object()) return;
    Gap();
    for (const Json& bot : PartOf(m_said->state, "bots")) DrawBot(app, bot);
    if (TextButton(icon::kPlus, "New bot")) m_form = Form{}, m_said->problem.clear();
    DrawDeeds();
}

bool BotsPage::DrawPull(App& app, Form& form) {
    if (app.pulls.Chosen().empty()) {
        Gap();
        Wrapped("The editor watches the repositories that you chose in Pull Requests, with the logins of gh and glab. None is chosen yet.", color::kGold);
        if (TextButton(icon::kPlus, "Choose Repositories")) app.OpenDocument(std::string(kRepositoriesDocument)), m_form.reset(), ImGui::CloseCurrentPopup();
        return false;
    }
    Field("What happens");
    if (BeginSelect("##moment", kMomentNames[static_cast<size_t>(form.moment)])) {
        for (int i = 0; i < static_cast<int>(kMomentNames.size()); ++i)
            if (MenuEntry(kMomentNames[static_cast<size_t>(i)], nullptr, nullptr, i == form.moment)) form.moment = i;
        ImGui::EndCombo();
    } else {
        NameItem("What happens to the pull request");
    }
    // The words of before go only when the person did not write in them.
    if (form.text.empty() || std::ranges::contains(kFirstWords, form.text)) form.text = form.moment == kNew ? "" : kFirstWords[static_cast<size_t>(form.moment)];
    if (form.moment == 1) Muted("GitLab tells it only where a request for changes keeps it from the merge.");
    Field("Repository");
    if (!BeginSelect("##repository", !form.repository.empty() ? form.repository.c_str() : form.moment == kNew ? "All that I chose" : "Choose the repository")) return NameItem("Repository of the bot"), true;
    if (form.moment == kNew && MenuEntry("All that I chose", nullptr, nullptr, form.repository.empty())) form.repository.clear();
    for (const ForgeRepository& each : app.pulls.Chosen())
        if (MenuEntry(each.Key().c_str(), nullptr, nullptr, form.repository == each.Key())) form.repository = each.Key();
    ImGui::EndCombo();
    return true;
}

void BotsPage::DrawProjects(Form& form) const {
    if (!BeginSelect("##project", form.folder.empty() ? form.when >= 2 ? "Choose a project" : "Any project" : ProjectName(form.folder).c_str())) return NameItem("Project of the bot");
    if (form.when < 2 && MenuEntry("Any project", nullptr, nullptr, form.folder.empty())) form.folder.clear();
    std::vector<std::string> seen;
    for (const Json& each : PartOf(m_said->state, "projects")) {
        const std::string folder = TextOf(each, "folder");
        if (std::ranges::contains(seen, folder)) continue;
        seen.push_back(folder);
        if (MenuEntry(std::format("{}##{}", ProjectName(folder), folder).c_str(), nullptr, nullptr, form.folder == folder)) form.folder = folder;
    }
    ImGui::EndCombo();
}

void BotsPage::DrawWords(Form& form) const {
    if (form.when == kPull && form.moment == kNew) {
        Gap();
        return Wrapped("The editor reviews it as with the button Review Only: Claude reads the changes and has no tools. You see the result on its page. Nothing is approved, merged or sent.", color::kMuted);
    }
    Field(form.when == kPull ? "Project where the agent works" : "Where");
    DrawProjects(form);
    if (form.when == 2) Muted("It opens a new conversation. The project has to be open at that time.");
    else if (form.when == kPull) Muted("It opens a new conversation there.");
    else Checkbox("In a new conversation, which knows nothing of this one", &form.isNew);
    Field("What it says to the agent");
    ImGui::InputTextMultiline("##text", &form.text, {-FLT_MIN, Px(form.proposed > 0 ? 200 : 120)}, ImGuiInputTextFlags_WordWrap);
    NameItem("Words of the bot");
}

void BotsPage::DrawForm(App& app, bool isOn) {
    Form& form = *m_form;
    Strong(form.proposed > 0 ? "An agent proposes this bot" : form.id.empty() ? "New bot" : "Change the bot");
    if (form.proposed > 0) Wrapped("Read what it says before you save it. It goes to your agents as your own words, and each time costs tokens.", color::kMuted);
    Field("Name");
    ImGui::InputText("##name", &form.name);
    NameItem("Name of the bot");
    Field("When");
    if (BeginSelect("##when", kWhenNames[static_cast<size_t>(form.when)])) {
        for (int i = 0; i < static_cast<int>(kWhenNames.size()); ++i)
            if (MenuEntry(kWhenNames[static_cast<size_t>(i)], nullptr, nullptr, i == form.when)) {
                form.when = i;
                if (i != kPull && std::ranges::contains(kFirstWords, form.text)) form.text.clear();
            }
        ImGui::EndCombo();
    } else {
        NameItem("When the bot works");
    }
    if (form.when == 0) {
        Field("Only after a turn of this many minutes. 0 is every turn");
        ImGui::SliderInt("##minutes", &form.minutes, 0, 30);
        NameItem("Minutes of the turn");
    } else if (form.when == 2) {
        Gap();
        Muted("Hour and minute");
        ImGui::SetNextItemWidth(Px(100));
        ImGui::SliderInt("##hour", &form.hour, 0, 23, "%02d");
        NameItem("Hour");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(Px(100));
        ImGui::SliderInt("##minute", &form.minute, 0, 59, "%02d");
        NameItem("Minute");
        ImGui::SameLine();
        Checkbox("Only Monday to Friday", &form.isWorkday);
    }
    const bool canSave = form.when != kPull || DrawPull(app, form);
    if (!m_form) return;
    if (canSave) DrawWords(form);
    Gap();
    if (form.proposed > 0 && !isOn) {
        Wrapped("Bots are off, and this one works only when they are on.", color::kGold);
        if (TextButton(icon::kPower, "Turn bots on") && MayPress()) TurnOn();
        Gap();
    }
    ImGui::BeginDisabled(!canSave || !m_said->state.is_object() || ImGui::GetTime() < form.proposed + kRestsFor);
    if (TextButton(icon::kCheck, "Save", true)) Press(app, "bots.save", {{"bot", BotOf(form)}});
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (TextButton(icon::kX, "Cancel")) m_form.reset(), m_said->problem.clear();
}

void BotsPage::Draw(App& app) {
    if (std::exchange(m_opens, false)) ImGui::OpenPopup(kTitle), m_nextLook = 0, m_said->problem.clear(), m_form = m_form && m_form->proposed > 0 ? m_form : std::nullopt;
    if (!ImGui::IsPopupOpen(kTitle)) return m_form.reset();
    const ImVec2 window = ImGui::GetMainViewport()->Size;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSizeConstraints({Px(540), 0}, {Px(540), window.y - Px(40)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
        const Settings& settings = GetSettings();
        const bool isOn = settings.On("bots.enabled") && settings.On("host.enabled");
        if (std::exchange(m_said->isDone, false)) m_form.reset();
        if (!m_said->problem.empty()) Wrapped(m_said->problem, color::kGold), Gap();
        ImGui::BeginDisabled(!MayPress() || m_said->isWaiting);
        if (!settings.On("remote.enabled")) {
            Wrapped("Turn on the setting \"Let other programs control the editor\" first. The bots need it to reach the agents.", color::kGold);
        } else {
            if (settings.On("host.enabled")) Look(app);
            if (isOn && app.link.Now() == HostLink::State::Stopped) Wrapped(app.link.Problem(), color::kGold);
            if (m_form) DrawForm(app, isOn);
            else DrawList(app, isOn);
        }
        ImGui::EndDisabled();
        if (!m_form) {
            Gap();
            ImGui::Separator();
            Gap();
            if (TextButton(icon::kX, "Close") || ImGui::Shortcut(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

} // namespace next
