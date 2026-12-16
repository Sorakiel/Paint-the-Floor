#pragma once

#include "session.hpp"
#include <SFML/Graphics.hpp>
#include <array>
#include <vector>

namespace client {

// Screen описывает видимую страницу, Action обозначает действие на ней.
// Несколько страниц могут работать с одной фазой соединения.
enum class Screen { Connect, Lobby, Room, Match, Result, Scores, Chat, Watch, Achievements, Account };
enum class Action {
    Connect,
    Disconnect,
    Back,
    Create,
    Join,
    Watch,
    Refresh,
    Prev,
    Next,
    Ready,
    Leave,
    Scores,
    Chat,
    Post,
    Achievements,
    Account,
    AccountSubmit,
    AccountSwitch
};
enum Field { Nickname, Host, Port, FieldCount };

// Здесь храним локальные данные формы и навигации. Состояние матча и игроков
// читаем из Session, чтобы не поддерживать две копии карты.
struct ViewState {
    Screen screen = Screen::Connect;
    std::array<sf::String, FieldCount> fields = {L"", L"127.0.0.1", L"54000"};
    // Для стандартного гостевого порта выбираем соседний TLS-порт сервера.
    // Если пользователь ввёл свой порт, используем его без пересчёта.
    sf::String accountPort() const {
        return fields[Port] == L"54000" ? sf::String(L"54001") : fields[Port];
    }
    sf::String login, password, draft, notice;
    bool registration = false, selectAll = false;
    int focus = 0, page = 0, awardPage = 0;
};

// Кнопка хранит и прямоугольник для попадания мышью, и действие. Номер комнаты
// позволяет выбрать нужную строку даже после смены страницы списка.
struct Button {
    sf::FloatRect bounds;
    sf::String label;
    Action action;
    int room = 0;
    bool enabled = true;
};

sf::String displayText(const std::string& utf8);
int fieldCount(Screen screen);
sf::FloatRect fieldBounds(Screen screen, int index);
sf::String& fieldValue(ViewState& view, int index);
int lastRoomPage(const Session& session);
std::vector<Button> buttons(const ViewState& view, const Session& session);
void drawScreen(sf::RenderWindow& window, const sf::Font& font, const ViewState& view,
                const Session& session);

} // namespace client
