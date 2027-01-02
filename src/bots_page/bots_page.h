#pragma once
#include "platform/json_text.h"
#include <memory>
#include <optional>
#include <string>

namespace next {

class App;

/// The window of the command "Bots: Open": what is done by itself when a turn ends, when it fails or at a time, and what was done.
/// The host keeps the bots and lets them work. See docs/specs/bots.md.
class BotsPage {
public:
    void Show() { m_opens = true; }
    /// Opens the window with a bot that an agent wrote. It counts only when the person saves it. False while the person writes one.
    bool Propose(const Json& bot);
    /// Over the window, in every frame.
    void Draw(App& app);
    /// If this is the number of the last press. It is used up then.
    bool TakePress(const std::string& number);
    /// Steps stand for the person and their accounts are at stake, so nothing is pressed.
    bool isDriven = false;

private:
    /// What the host said. The window may be closed by then.
    struct Said {
        /// Null until the first answer.
        Json state;
        bool isLooking = false;
        std::string press;
        bool isWaiting = false;
        std::string problem;
        /// The last change was taken, so the form can close.
        bool isDone = false;
    };
    /// A bot while the person writes it.
    struct Form {
        std::string id, name, folder, text;
        bool isOn = true, isNew = false, isWorkday = false;
        int when = 0, minutes = 2, hour = 8, minute = 0;
        /// Of a pull request: what happened, and where.
        int moment = 0;
        std::string repository = {};
        /// When an agent proposed it, 0 when the person began it.
        double proposed = 0;
    };

    bool MayPress() const;
    void Look(App& app);
    /// Asks the host for something that only a press of the person does.
    void Press(App& app, const char* method, Json parameters);
    static Form FormOf(const Json& bot);
    static Json BotOf(const Form& form);
    void TurnOn();
    std::string ProjectName(const std::string& folder) const;
    void DrawList(App& app, bool isOn);
    void DrawBot(App& app, const Json& bot);
    void DrawDeeds() const;
    void DrawForm(App& app, bool isOn);
    void DrawProjects(Form& form) const;
    void DrawWords(Form& form) const;
    /// False when the person has to choose repositories first.
    bool DrawPull(App& app, Form& form);

    std::shared_ptr<Said> m_said = std::make_shared<Said>();
    std::optional<Form> m_form;
    bool m_opens = false;
    double m_nextLook = 0;
};

} // namespace next
