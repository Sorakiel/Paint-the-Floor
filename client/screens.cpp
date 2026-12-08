#include "screens.hpp"

#include <cmath>
#include <string>

namespace client {

const std::array<sf::FloatRect, FieldCount> fieldBounds = {{
    {44, 217, 380, 48}, {44, 311, 252, 48}, {312, 311, 112, 48}
}};

const std::vector<Button>& buttons(Screen screen) {
    static const std::vector<Button> connect = {
        {{44, 414, 380, 50}, L"Подключиться", Screen::Lobby}
    };
    static const std::vector<Button> lobby = {
        {{44, 350, 240, 48}, L"Открыть макет матча", Screen::Match},
        {{302, 350, 158, 48}, L"Рейтинг", Screen::Scores},
        {{44, 459, 177, 42}, L"Отключиться", Screen::Connect}
    };
    static const std::vector<Button> match = {
        {{588, 367, 256, 48}, L"Посмотреть итог", Screen::Result},
        {{588, 431, 256, 44}, L"В лобби", Screen::Lobby}
    };
    static const std::vector<Button> result = {
        {{44, 405, 184, 48}, L"В лобби", Screen::Lobby},
        {{246, 405, 164, 48}, L"Рейтинг", Screen::Scores}
    };
    static const std::vector<Button> scores = {
        {{44, 405, 184, 48}, L"В лобби", Screen::Lobby}
    };
    switch (screen) {
        case Screen::Connect: return connect;
        case Screen::Lobby:   return lobby;
        case Screen::Match:   return match;
        case Screen::Result:  return result;
        case Screen::Scores:  return scores;
    }
    return connect;
}

namespace {

const sf::Color paper(246, 245, 239), ink(31, 47, 42), muted(82, 99, 91);
const sf::Color line(187, 198, 185), accent(23, 86, 69), boardBase(27, 46, 43);
const sf::Color tile(51, 72, 66), coral(255, 139, 103), mint(115, 218, 180);

void box(sf::RenderTarget& target, sf::FloatRect bounds, sf::Color fill) {
    sf::RectangleShape shape({bounds.width, bounds.height});
    shape.setPosition(bounds.left, bounds.top);
    shape.setFillColor(fill);
    target.draw(shape);
}

void label(sf::RenderTarget& target, const sf::Font& font, const sf::String& value,
           float x, float y, unsigned size, sf::Color color = ink, bool bold = false) {
    sf::Text text(value, font, size);
    if (bold) text.setStyle(sf::Text::Bold);
    text.setFillColor(color);
    text.setPosition(x, y);
    target.draw(text);
}

void token(sf::RenderTarget& target, float x, float y, float step, sf::Color color) {
    const float radius = step * 0.32f;
    sf::CircleShape shape(radius);
    shape.setOrigin(radius, radius);
    shape.setPosition(x + (step - 1) / 2, y + (step - 1) / 2);
    shape.setFillColor(boardBase);
    shape.setOutlineColor(color);
    shape.setOutlineThickness(2.f);
    target.draw(shape);
}

void board(sf::RenderTarget& target, float x, float y, float step, bool example) {
    constexpr int width = 20, height = 15;
    sf::VertexArray cells(sf::Quads, 4 * width * height);
    auto colorCell = [&](sf::Vector2i p, sf::Color color) {
        int offset = 4 * (p.y * width + p.x);
        for (int i = 0; i < 4; ++i) cells[offset + i].color = color;
    };
    for (int row = 0; row < height; ++row) {
        for (int col = 0; col < width; ++col) {
            int offset = 4 * (row * width + col);
            float left = x + col * step, top = y + row * step;
            float right = left + step - 1, bottom = top + step - 1;
            cells[offset]     = sf::Vertex({left, top}, tile);
            cells[offset + 1] = sf::Vertex({right, top}, tile);
            cells[offset + 2] = sf::Vertex({right, bottom}, tile);
            cells[offset + 3] = sf::Vertex({left, bottom}, tile);
        }
    }

    sf::Vector2i first(0, 0), second(width - 1, height - 1);
    if (example) {
        // Иллюстрация на экране подключения. Во время игры клетки сообщает сервер.
        const std::array<sf::Vector2i, 12> trail1 = {{
            {0, 2}, {1, 2}, {2, 2}, {2, 3}, {2, 4}, {3, 4},
            {4, 4}, {5, 4}, {5, 5}, {5, 6}, {6, 6}, {7, 6}
        }};
        const std::array<sf::Vector2i, 11> trail2 = {{
            {19, 12}, {18, 12}, {17, 12}, {17, 11}, {17, 10}, {16, 10},
            {15, 10}, {14, 10}, {14, 9}, {13, 9}, {12, 9}
        }};
        for (auto p : trail1) colorCell(p, coral);
        for (auto p : trail2) colorCell(p, mint);
        first = trail1.back();
        second = trail2.back();
    }
    target.draw(cells);
    token(target, x + first.x * step, y + first.y * step, step, coral);
    token(target, x + second.x * step, y + second.y * step, step, mint);
}

void drawField(sf::RenderTarget& target, const sf::Font& font, const ViewState& state, int index) {
    static const wchar_t* names[] = {L"Ник игрока", L"Адрес сервера", L"Порт"};
    const auto r = fieldBounds[index];
    const bool active = state.focus == index;
    label(target, font, names[index], r.left, r.top - 27, 15, muted, true);
    box(target, r, active ? accent : line);
    const float border = active ? 2.f : 1.f;
    box(target, {r.left + border, r.top + border, r.width - 2 * border, r.height - 2 * border}, sf::Color::White);

    const bool placeholder = index == Nickname && state.fields[index].isEmpty();
    sf::String visible = placeholder ? sf::String(L"Введите ник") : state.fields[index];
    sf::Text text(visible, font, 19);
    while (text.getLocalBounds().width > r.width - 32 && !visible.isEmpty()) {
        visible.erase(0, 1);
        text.setString(visible);
    }
    text.setPosition(r.left + 13, r.top + 10);
    text.setFillColor(placeholder ? muted : ink);
    if (active && state.selectAll && !placeholder)
        box(target, {r.left + 11, r.top + 9, text.getLocalBounds().width + 6, 28}, mint);
    target.draw(text);
    if (active && !state.selectAll && !placeholder)
        box(target, {std::round(text.findCharacterPos(visible.getSize()).x) + 2, r.top + 12, 1, 24}, accent);
}

void connectScreen(sf::RenderTarget& target, const sf::Font& font, const ViewState& state) {
    label(target, font, L"Подключение", 44, 98, 42, ink, true);
    for (int i = 0; i < FieldCount; ++i) drawField(target, font, state, i);
    label(target, font, state.error, 44, 372, 15, sf::Color(156, 49, 37));

    box(target, {480, 100, 404, 411}, boardBase);
    label(target, font, L"Поле матча", 512, 122, 22, paper, true);
    label(target, font, L"20 × 15", 775, 127, 16, mint);
    board(target, 522, 179, 16, true);
    box(target, {522, 455, 13, 13}, coral);
    label(target, font, L"Игрок 1", 545, 448, 17, paper);
    box(target, {692, 455, 13, 13}, mint);
    label(target, font, L"Игрок 2", 715, 448, 17, paper);
}

void lobbyScreen(sf::RenderTarget& target, const sf::Font& font, const ViewState& state) {
    label(target, font, L"Лобби", 44, 97, 42, ink, true);
    label(target, font, sf::String(L"Игрок №") + std::to_wstring(state.playerId) +
          L"  ·  " + state.fields[Nickname], 45, 159, 19, accent);
    box(target, {44, 218, 840, 98}, sf::Color::White);
    label(target, font, L"Комнаты", 67, 230, 22, ink, true);
    label(target, font, L"Список комнат пуст.", 67, 271, 17, muted);
}

void matchScreen(sf::RenderTarget& target, const sf::Font& font, const ViewState& state) {
    label(target, font, L"Матч", 44, 86, 40, ink, true);
    label(target, font, L"Предпросмотр", 167, 107, 17, muted);
    box(target, {44, 155, 496, 376}, boardBase);
    board(target, 52, 163, 24, false);
    label(target, font, L"До конца раунда", 588, 155, 16, muted);
    label(target, font, L"01:00", 588, 178, 39, ink, true);
    box(target, {588, 243, 256, 1}, line);
    box(target, {589, 268, 14, 14}, coral);
    sf::String nickname = state.fields[Nickname];
    sf::Text name(nickname, font, 16);
    while (name.getLocalBounds().width > 220 && !nickname.isEmpty()) {
        nickname.erase(nickname.getSize() - 1);
        name.setString(nickname + L"…");
    }
    label(target, font, name.getString(), 614, 258, 16);
    label(target, font, L"0", 855, 257, 18, ink, true);
    box(target, {589, 310, 14, 14}, mint);
    label(target, font, L"Игрок 2", 614, 300, 16);
    label(target, font, L"0", 855, 299, 18, ink, true);
}

void resultScreen(sf::RenderTarget& target, const sf::Font& font) {
    label(target, font, L"Результат", 44, 97, 42, ink, true);
    label(target, font, L"Предпросмотр", 45, 159, 17, muted);
    box(target, {44, 218, 840, 147}, boardBase);
    label(target, font, L"Ничья", 71, 240, 32, paper, true);
    label(target, font, L"Время раунда истекло", 73, 300, 18, paper);
    label(target, font, L"0 : 0", 715, 247, 44, mint, true);
}

void scoresScreen(sf::RenderTarget& target, const sf::Font& font) {
    label(target, font, L"Рейтинг", 44, 97, 42, ink, true);
    label(target, font, L"Десять лучших результатов", 45, 159, 19, muted);
    box(target, {44, 218, 840, 119}, sf::Color::White);
    label(target, font, L"Завершённых матчей пока нет.", 68, 261, 20, ink);
}

} // namespace

void drawScreen(sf::RenderWindow& window, const sf::Font& font, const ViewState& state) {
    window.clear(paper);
    box(window, {44, 25, 10, 10}, accent);
    box(window, {56, 25, 10, 10}, coral);
    box(window, {44, 37, 10, 10}, mint);
    box(window, {56, 37, 10, 10}, ink);
    label(window, font, L"Paint the Floor", 80, 18, 22, ink, true);
    label(window, font, L"Локальная заглушка", 710, 24, 16, muted);
    box(window, {44, 69, 840, 1}, line);

    switch (state.screen) {
        case Screen::Connect: connectScreen(window, font, state); break;
        case Screen::Lobby:   lobbyScreen(window, font, state); break;
        case Screen::Match:   matchScreen(window, font, state); break;
        case Screen::Result:  resultScreen(window, font); break;
        case Screen::Scores:  scoresScreen(window, font); break;
    }

    const auto mouse = window.mapPixelToCoords(sf::Mouse::getPosition(window));
    const auto& actions = buttons(state.screen);
    const int first = state.screen == Screen::Connect ? FieldCount : 0;
    for (std::size_t i = 0; i < actions.size(); ++i) {
        const auto& b = actions[i];
        const auto r = b.bounds;
        const bool active = r.contains(mouse) || state.focus == first + static_cast<int>(i);
        box(window, r, i == 0 ? (active ? ink : accent) : (active ? accent : line));
        if (i != 0) box(window, {r.left + 1, r.top + 1, r.width - 2, r.height - 2}, paper);
        sf::Text text(state.waiting ? L"Подключение…" : b.label, font, 17);
        text.setStyle(sf::Text::Bold);
        text.setFillColor(i == 0 ? sf::Color::White : ink);
        auto bounds = text.getLocalBounds();
        text.setPosition(std::round(r.left + (r.width - bounds.width) / 2 - bounds.left),
                         std::round(r.top + (r.height - bounds.height) / 2 - bounds.top));
        window.draw(text);
    }
    box(window, {44, 550, 840, 1}, line);
    label(window, font, state.screen == Screen::Connect ? L"Tab — выбор поля     Enter — подключиться"
          : L"Tab — выбор действия     Enter — открыть     Esc — назад", 44, 565, 14, muted);
    window.display();
}

} // namespace client
