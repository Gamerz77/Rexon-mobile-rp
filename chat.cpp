#include "chat.h"
#include <ctime>
#include <cfloat>
#include "../gui.h"
#include "../../main.h"
#include "../../game/game.h"
#include "../../net/netgame.h"
#include "../../gui/gui.h"
#include "../settings.h"
#include "java/jniutil.h"
#include "../../playertags.h"

extern UI* pUI;
extern CGame* pGame;
extern CNetGame* pNetGame;
extern CSettings* pSettings;
extern CJavaWrapper* pJavaWrapper;

Chat* pChat = nullptr;

std::string Chat::timeStamp()
{
    time_t now = time(nullptr);
    struct tm lt {};
    localtime_r(&now, &lt);
    char buf[8];
    snprintf(buf, sizeof(buf), "%02d:%02d", lt.tm_hour, lt.tm_min);
    return std::string(buf);
}

std::string Chat::colorCode(const ImColor& c)
{
    auto ch = [](float v) { int i = (int)(v * 255.0f + 0.5f); return i < 0 ? 0 : (i > 255 ? 255 : i); };
    char buf[12];
    snprintf(buf, sizeof(buf), "{%02X%02X%02X}", ch(c.Value.x), ch(c.Value.y), ch(c.Value.z));
    return std::string(buf);
}

float Chat::timeIndent()
{
    // width of "00:00 " in the chat font: continuation lines start under the message text
    ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
    const char* sample = "00:00 ";
    return font->CalcTextSizeA(UISettings::fontSize() / 2, FLT_MAX, 0.0f, sample, sample + 6).x;
}

Chat::Chat()
        : ListBox(), m_showingChat(true), m_keyboardActive(false)
{
    pChat = this;
}

void Chat::addMessage(const std::string& message, const ImColor& color)
{
    // kept while the chat is hidden too: showing it again shows what was said meanwhile
    float charWidth = 7.0f;
    float maxWidth = UISettings::m_chatSize.x - 10.0f - 6 * charWidth;   // room for "HH:MM "

    const std::string stamp = "{FFFFFF}" + timeStamp() + " " + colorCode(color);
    const float indent = timeIndent();
    bool first = true;
    auto push = [&](const std::string& text) {
        this->addItem(first ? new MessageItem(stamp + text, color) : new MessageItem(text, color, indent));
        first = false;
    };

    std::string line;
    std::string word;
    for (size_t i = 0; i <= message.size(); i++)
    {
        char c = (i < message.size()) ? message[i] : ' ';
        if (c == ' ' || c == '\n')
        {
            if ((line.size() + word.size()) * charWidth > maxWidth)
            {
                push(line);
                line = word + " ";
            }
            else
            {
                line += word + " ";
            }

            word.clear();

            if (c == '\n')
            {
                push(line);
                line.clear();
            }
        }
        else
        {
            word += c;
        }
    }

    if (!line.empty())
    {
        push(line);
    }

    while (this->itemsCount() > UISettings::chatMaxMessages())
        this->removeItem(0);

    this->setScrollY(1.0f);
}

void Chat::addChatMessage(const std::string& message, const std::string& nick, const ImColor& nick_color)
{
    float charWidth = 7.0f;
    float nickWidth = nick.size() * charWidth;
    float maxWidth = UISettings::m_chatSize.x - 10.0f - nickWidth - 6 * charWidth;   // room for "HH:MM "

    const std::string stampedNick = "{FFFFFF}" + timeStamp() + " " + colorCode(nick_color) + nick;
    const float indent = timeIndent();
    bool first = true;
    auto push = [&](const std::string& text) {
        this->addItem(first ? new PlayerMessageItem(text, stampedNick, nick_color)
                            : new PlayerMessageItem(text, nick, nick_color, indent));
        first = false;
    };

    std::string line;
    std::string word;
    for (size_t i = 0; i <= message.size(); i++)
    {
        char c = (i < message.size()) ? message[i] : ' ';
        if (c == ' ' || c == '\n')
        {
            if ((line.size() + word.size()) * charWidth > maxWidth)
            {
                push(line);
                line = word + " ";
            }
            else
            {
                line += word + " ";
            }

            word.clear();

            if (c == '\n')
            {
                push(line);
                line.clear();
            }
        }
        else
        {
            word += c;
        }
    }

    if (!line.empty())
    {
        push(line);
    }

    while (this->itemsCount() > UISettings::chatMaxMessages())
        this->removeItem(0);

    this->setScrollY(1.0f);
}

void Chat::addInfoMessage(const std::string& format, ...)
{
    char tmp_buf[512];
    va_list args;
    va_start(args, format);
    vsprintf(tmp_buf, format.c_str(), args);
    va_end(args);

    addMessage(std::string(tmp_buf), ImColor(0x00, 0xc8, 0xc8));
}

void Chat::addDebugMessage(const std::string& format, ...)
{
    char tmp_buf[512];
    va_list args;
    va_start(args, format);
    vsprintf(tmp_buf, format.c_str(), args);
    va_end(args);

    addMessage(std::string(tmp_buf), ImColor(0xbe, 0xbe, 0xbe));
}

void Chat::addClientMessage(const std::string& message, const ImColor& color)
{
    addMessage(message, color);
}

void Chat::touchPopEvent()
{
    if (pUI && pUI->playertablist() && pUI->playertablist()->visible()) return;
    if (!m_showingChat) return;   // hidden: the HUD chat button shows it again

    if (m_keyboardActive)
    {
        if (pUI)
            pUI->keyboard()->hide();
        m_keyboardActive = false;
    }
    else
    {
        if (pUI)
            pUI->keyboard()->show(this);
        m_keyboardActive = true;
    }
}

void Chat::keyboardEvent(const std::string& input)
{
    m_keyboardActive = false;   // the chat bar was closed (sent or cancelled with empty text)
    if (input.empty() || !pNetGame) return;

    if (input[0] == '/')
    {
        if (!commandClient(input))
            pNetGame->SendChatCommand(input.c_str());
    }
    else
        pNetGame->SendChatMessage(input.c_str());

    if (pUI)
        pUI->keyboard()->hide();

    m_keyboardActive = false;
}

bool Chat::commandClient(const std::string& command)
{
    if (command == "/tab")
    {
        PlayerTabList* tab = pUI->playertablist();
        pNetGame->UpdatePlayerScoresAndPings();
        tab->show();
        return true;
    }

    if (command == "/hidechat")
    {
        if (pChat) pChat->toggleVisibility();
        return true;
    }

    if (command == "/fpsinfo")
    {
        if (pUI)
        {
            pUI->ToggleFPSInfo();
        }
        return true;
    }

    return false;
}

void Chat::applyLimit()
{
    float lim = m_limit.load();
    if (lim == m_appliedLimit) return;
    m_appliedLimit = lim;

    const ImVec2 full = UISettings::chatSize();
    float h = full.y;
    m_limitHidesAll = false;
    if (lim > 0.0f)
    {
        // whole lines only, so no line is cut in half
        float item = UISettings::chatItemSize().y;
        int lines = item > 0.0f ? (int)((lim - absolutePosition().y) / item) : 0;
        if (lines < 1)
        {
            lines = 1;
            m_limitHidesAll = true;
        }
        if (lines * item < h) h = lines * item;
    }
    this->setFixedSize(ImVec2(full.x, h));
    this->setScrollY(1.0f);   // newest lines stay visible
}

void Chat::draw(ImGuiRenderer* renderer)
{
    applyLimit();
    if (!m_showingChat || m_limitHidesAll) return;
    ListBox::draw(renderer);
}

void Chat::activateEvent(bool active)
{
    this->setScrollable(active);

    if (!active)
    {
        m_keyboardActive = false;
    }
}