#pragma once

#include <list>
#include <atomic>
#include "../gui.h"

class Chat : public ListBox
{
public:
    Chat();

    void addChatMessage(const std::string& message, const std::string& nick, const ImColor& nick_color);
    void addInfoMessage(const std::string& format, ...);
    void addDebugMessage(const std::string& format, ...);
    void addClientMessage(const std::string& message, const ImColor& color);

    virtual void draw(ImGuiRenderer* renderer) override;

    virtual void activateEvent(bool active) override;
    virtual void touchPopEvent() override;
    virtual void keyboardEvent(const std::string& input) override;

    [[maybe_unused]] static bool commandClient(const std::string& command);

    static std::string sDevTagNick;

    void toggleVisibility() { m_showingChat = !m_showingChat; }
    bool isVisible() const { return m_showingChat; }

    // Chat bar open (Java CustomKeyboard): the lines end above screen y `y` so the bar never covers them; 0 = normal.
    // Called from the Android UI thread, applied in draw() on the render thread.
    void setLimit(float y) { m_limit.store(y); }
    // bottom edge of the chat area in screen px (the HUD's chat button sits under it)
    float fullBottom() const { return UISettings::chatPos().y + UISettings::chatSize().y; }

    bool isKeyboardActive() const { return m_keyboardActive; }
    void setKeyboardActive(bool active) { m_keyboardActive = active; }

private:
    void addMessage(const std::string& messsage, const ImColor& color = ImColor(1.0f, 1.0f, 1.0f));
    void addPlayerMessage(const std::string& message, const std::string& nick, const ImColor& nick_color);

    // v2: every message starts with a white "HH:MM" (device time); wrapped lines are indented to the text
    static std::string timeStamp();
    static std::string colorCode(const ImColor& color);
    static float timeIndent();

    bool m_showingChat = true;
    bool m_keyboardActive = false;

    void applyLimit();
    std::atomic<float> m_limit{0.0f};
    float m_appliedLimit = 0.0f;
    bool m_limitHidesAll = false;

    class MessageItem : public ListBoxItem
    {
    public:
        MessageItem(const std::string& message, const ImColor& color, float indent = 0.0f)
                : m_indent(indent)
        {
            m_text = new Label(message, color, true, UISettings::fontSize() / 2);
            this->addChild(m_text);
        }

        void performLayout() override
        {
            m_text->performLayout();
            m_text->setPosition(ImVec2(m_indent, (height() - m_text->height()) / 2));
        }

    private:
        Label* m_text;
        float m_indent;
    };

    class PlayerMessageItem : public ListBoxItem
    {
    public:
        PlayerMessageItem(const std::string& message, const std::string& nick, const ImColor& nick_color, float indent = 0.0f)
                : m_indent(indent)
        {
            m_nick = new Label(nick, nick_color, true, UISettings::fontSize() / 2);
            m_text = new Label(": " + message, ImColor(1.0f, 1.0f, 1.0f), true, UISettings::fontSize() / 2);
            this->addChild(m_nick);
            this->addChild(m_text);
        }

        void performLayout() override
        {
            m_nick->performLayout();
            m_nick->setPosition(ImVec2(m_indent, (height() - m_nick->height()) / 2));

            m_text->performLayout();
            m_text->setPosition(ImVec2(m_nick->position().x + m_nick->width(), (height() - m_text->height()) / 2));
        }

    private:
        Label* m_nick;
        Label* m_text;
        float m_indent;
    };
};