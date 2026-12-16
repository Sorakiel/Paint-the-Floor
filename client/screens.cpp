#include "screens.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace client {

// Строки, пришедшие по сети, уже закодированы в UTF-8. Явное декодирование
// позволяет показать кириллицу независимо от системной кодовой страницы.
sf::String displayText(const std::string& text) {
    return sf::String::fromUtf8(text.begin(), text.end());
}

int fieldCount(Screen screen) {
    if (screen == Screen::Connect)
        return FieldCount;
    if (screen == Screen::Account)
        return 2;
    if (screen == Screen::Chat)
        return 1;
    return 0;
}

sf::FloatRect fieldBounds(Screen screen, int index) {
    if (screen == Screen::Chat)
        return {44, 413, 619, 46};
    if (screen == Screen::Account)
        return {44, 219.f + 84.f * index, 402, 46};
    static const std::array<sf::FloatRect, FieldCount> boxes = {
        {{44, 217, 380, 48}, {44, 311, 252, 48}, {312, 311, 112, 48}}};
    return boxes[index];
}

sf::String& fieldValue(ViewState& v, int i) {
    if (v.screen == Screen::Chat)
        return v.draft;
    if (v.screen == Screen::Account)
        return i == 0 ? v.login : v.password;
    return v.fields[i];
}

constexpr int roomsPerPage = 4;
int lastRoomPage(const Session& s) {
    return s.rooms.empty() ? 0 : (static_cast<int>(s.rooms.size()) - 1) / roomsPerPage;
}

// Набор кнопок вычисляется из текущего состояния. Этим же списком пользуются
// отрисовка и обработка ввода, поэтому у кнопки одна область и один признак доступности.
std::vector<Button> buttons(const ViewState& v, const Session& s) {
    using A = Action;
    const Button back{{44, 466, 155, 39}, L"Назад", A::Back};
    switch (v.screen) {
        case Screen::Connect:
            return {{{44, 407, 380, 48}, L"Подключиться", A::Connect, 0, s.phase != Phase::Connecting},
                    {{44, 467, 380, 41}, L"Вход и регистрация", A::Account, 0, s.phase != Phase::Connecting}};
        case Screen::Lobby: {
            std::vector<Button> actions{
                {{44, 409, 200, 43}, L"Создать комнату", A::Create, 0, !s.roomPending},
                {{258, 409, 165, 43}, L"Обновить", A::Refresh},
                {{44, 466, 126, 39}, L"Рейтинг", A::Scores},
                {{184, 466, 104, 39}, L"Чат", A::Chat},
                {{302, 466, 180, 39}, L"Достижения", A::Achievements},
                {{710, 466, 174, 39},
                 s.authenticated ? L"Выйти из аккаунта" : L"Отключиться",
                 A::Disconnect}};
            const int start = std::min(v.page, lastRoomPage(s)) * roomsPerPage;
            for (int i = start; i < int(s.rooms.size()) && i < start + roomsPerPage; ++i) {
                const auto& r = s.rooms[i];
                actions.push_back({{712, 196.f + (i - start) * 48.f, 154, 34},
                                   r.playing ? L"Наблюдать" : (r.count < 2 ? L"Войти" : L"Заполнена"),
                                   r.playing ? A::Watch : A::Join,
                                   r.id,
                                   !s.roomPending && (r.playing || r.count < 2)});
            }
            if (lastRoomPage(s) > 0) {
                actions.push_back({{581, 409, 118, 43}, L"Раньше", A::Prev, 0, v.page > 0});
                actions.push_back({{713, 409, 154, 43}, L"Дальше", A::Next, 0, v.page < lastRoomPage(s)});
            }
            return actions;
        }
        case Screen::Room: {
            const bool ready = std::any_of(s.members.begin(), s.members.end(),
                                           [&](const Member& m) { return m.id == s.playerId && m.ready; });
            return {{{44, 384, 233, 48},
                     ready ? L"Снять готовность" : L"Готов к матчу",
                     A::Ready,
                     0,
                     !s.roomPending},
                    {{295, 384, 154, 48}, L"Чат комнаты", A::Chat},
                    {{44, 466, 210, 39}, L"Выйти из комнаты", A::Leave, 0, !s.roomPending}};
        }
        case Screen::Match:
            return {{{588, 432, 256, 46}, L"Покинуть матч", A::Leave, 0, !s.roomPending}};
        case Screen::Result:
            if (s.resultOffline)
                return {{{44, 405, 246, 48}, L"К подключению", A::Disconnect}};
            return {{{44, 405, 184, 48}, L"В лобби", A::Back}, {{246, 405, 164, 48}, L"Рейтинг", A::Scores}};
        case Screen::Scores:
            return {back};
        case Screen::Achievements:
            if (s.awards.size() <= 4)
                return {back};
            return {
                back,
                {{574, 466, 130, 39}, L"Раньше", A::Prev, 0, v.awardPage > 0},
                {{716, 466, 168, 39}, L"Дальше", A::Next, 0, (v.awardPage + 1) * 4 < int(s.awards.size())}};
        case Screen::Watch:
            return {{{588, 432, 256, 46}, L"В лобби", A::Leave, 0, !s.roomPending}};
        case Screen::Chat:
            return {{{679, 413, 205, 46}, L"Отправить", A::Post}, back};
        case Screen::Account:
            return {{{44, 378, 240, 46}, v.registration ? L"Зарегистрироваться" : L"Войти", A::AccountSubmit},
                    {{302, 378, 173, 46}, v.registration ? L"Ко входу" : L"К регистрации", A::AccountSwitch},
                    back};
    }
    return {};
}

namespace {

const sf::Color paper(246, 245, 239), ink(31, 47, 42), muted(82, 99, 91), line(187, 198, 185);
const sf::Color accent(23, 86, 69), boardBase(27, 46, 43), tile(51, 72, 66), coral(255, 139, 103),
    mint(115, 218, 180);
const sf::Color warn(151, 46, 33), white = sf::Color::White;
const std::array<sf::Color, 3> colors{tile, coral, mint};

void box(sf::RenderTarget& target, sf::FloatRect r, sf::Color color) {
    sf::RectangleShape shape({r.width, r.height});
    shape.setPosition(r.left, r.top);
    shape.setFillColor(color);
    target.draw(shape);
}

// Ограничиваем подпись по реальной ширине глифов. Обрезается только отображаемая
// копия, а исходное имя или сообщение в сеансе остаётся целиком.
void label(sf::RenderTarget& target, const sf::Font& font, const sf::String& value, float x, float y,
           unsigned size, sf::Color color = ink, bool bold = false, float maxWidth = 0) {
    sf::Text text(value, font, size);
    if (bold)
        text.setStyle(sf::Text::Bold);
    if (maxWidth > 0 && text.getLocalBounds().width > maxWidth) {
        auto shortText = value;
        do {
            shortText.erase(shortText.getSize() - 1);
            text.setString(shortText + L"…");
        } while (!shortText.isEmpty() && text.getLocalBounds().width > maxWidth);
    }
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

// Каждая клетка занимает четыре вершины одного массива. Остаток от деления индекса
// на ширину даёт столбец, целая часть даёт строку. Фишки рисуем поверх клеток.
void board(sf::RenderTarget& target, float x, float y, float step, const Match& m) {
    sf::VertexArray cells(sf::Quads, 4 * cellCount);
    for (int i = 0; i < cellCount; ++i) {
        auto color = colors[m.cells[i]];
        float left = x + (i % boardWidth) * step, top = y + (i / boardWidth) * step;
        float right = left + step - 1, bottom = top + step - 1;
        cells[i * 4] = sf::Vertex({left, top}, color);
        cells[i * 4 + 1] = sf::Vertex({right, top}, color);
        cells[i * 4 + 2] = sf::Vertex({right, bottom}, color);
        cells[i * 4 + 3] = sf::Vertex({left, bottom}, color);
    }
    target.draw(cells);
    for (int i = 0; i < 2; ++i)
        token(target, x + m.players[i].x * step, y + m.players[i].y * step, step, colors[i + 1]);
}

const Match& exampleBoard() {
    // Пример поля на экране подключения.
    static const auto example = [] {
        Match m;
        m.remainingMs = 42000;
        const int first[] = {40, 41, 42, 62, 82, 83, 84, 85, 105, 125, 126, 127};
        const int second[] = {259, 258, 257, 237, 217, 216, 215, 214, 194, 193, 192};
        for (int i : first)
            m.cells[i] = 1;
        for (int i : second)
            m.cells[i] = 2;
        m.players = {Player{3, "Ира", 7, 6, 12}, Player{4, "Марк", 12, 9, 11}};
        return m;
    }();
    return example;
}

// У длинного значения в поле ввода оставляем видимым конец строки. Пользователь
// видит последние введённые символы, даже когда строка шире рамки.
void field(sf::RenderTarget& target, const sf::Font& font, const ViewState& v, int index, const wchar_t* name,
           sf::String value, const wchar_t* hint = L"") {
    const auto r = fieldBounds(v.screen, index);
    const bool active = v.focus == index, empty = value.isEmpty();
    label(target, font, name, r.left, r.top - 26, 15, muted, true);
    box(target, r, active ? accent : line);
    const float border = active ? 2.f : 1.f;
    box(target, {r.left + border, r.top + border, r.width - 2 * border, r.height - 2 * border}, white);
    if (empty)
        value = hint;
    sf::Text text(value, font, 18);
    while (!value.isEmpty() && text.getLocalBounds().width > r.width - 32) {
        value.erase(0, 1);
        text.setString(value);
    }
    text.setPosition(r.left + 13, r.top + 10);
    text.setFillColor(empty ? muted : ink);
    if (active && v.selectAll && !empty)
        box(target, {r.left + 11, r.top + 9, text.getLocalBounds().width + 6, 27}, mint);
    target.draw(text);
    if (active && !v.selectAll && !empty)
        box(target, {std::round(text.findCharacterPos(value.getSize()).x) + 2, r.top + 12, 1, 23}, accent);
}

void connectScreen(sf::RenderTarget& t, const sf::Font& f, const ViewState& v) {
    label(t, f, L"Подключение", 44, 98, 42, ink, true);
    field(t, f, v, Nickname, L"Ник игрока", v.fields[Nickname], L"Введите ник");
    field(t, f, v, Host, L"Адрес сервера", v.fields[Host]);
    field(t, f, v, Port, L"Порт", v.fields[Port]);
    box(t, {480, 100, 404, 411}, boardBase);
    label(t, f, L"Поле матча", 512, 122, 22, paper, true);
    label(t, f, L"20 × 15", 775, 127, 16, mint);
    board(t, 522, 179, 16, exampleBoard());
    box(t, {522, 455, 13, 13}, coral);
    label(t, f, L"Игрок 1", 545, 448, 17, paper);
    box(t, {692, 455, 13, 13}, mint);
    label(t, f, L"Игрок 2", 715, 448, 17, paper);
}

void lobbyScreen(sf::RenderTarget& t, const sf::Font& f, const ViewState& v, const Session& s) {
    label(t, f, L"Лобби", 44, 86, 40, ink, true);
    label(t, f, displayText(s.nickname), 560, 103, 19, accent, true, 320);
    label(t, f, L"Комната", 64, 156, 15, muted, true);
    label(t, f, L"Игроки", 271, 156, 15, muted, true);
    label(t, f, L"Состояние", 442, 156, 15, muted, true);
    int start = std::min(v.page, lastRoomPage(s)) * roomsPerPage;
    if (s.rooms.empty())
        label(t, f, L"Комнат пока нет. Можно создать свою.", 64, 207, 18, muted);
    for (int i = start; i < int(s.rooms.size()) && i < start + roomsPerPage; ++i) {
        const auto& r = s.rooms[i];
        float y = 190.f + (i - start) * 48;
        box(t, {44, y, 840, 46}, white);
        label(t, f, L"№ " + std::to_wstring(r.id), 64, y + 9, 19, ink, true);
        label(t, f, std::to_wstring(r.count) + L" / 2", 271, y + 10, 18);
        label(t, f, r.playing ? L"Идёт матч" : L"Ожидание", 442, y + 10, 17, r.playing ? muted : accent);
    }
}

void roomScreen(sf::RenderTarget& t, const sf::Font& f, const Session& s) {
    label(t, f, L"Комната № " + std::to_wstring(s.roomId), 44, 86, 40, ink, true);
    label(t, f, L"Матч начнётся, когда оба игрока будут готовы.", 44, 152, 18, muted);
    for (int i = 0; i < 2; ++i) {
        float y = 206.f + i * 62;
        box(t, {44, y, 840, 56}, white);
        box(t, {65, y + 21, 14, 14}, colors[i + 1]);
        if (i >= int(s.members.size())) {
            label(t, f, L"Ожидание второго игрока…", 99, y + 15, 18, muted);
            continue;
        }
        const auto& p = s.members[i];
        label(t, f, displayText(p.name) + (p.id == s.playerId ? L"  (вы)" : L""), 99, y + 12, 20, ink, true,
              467);
        label(t, f, p.ready ? L"Готов" : L"Не готов", 665, y + 15, 17, p.ready ? accent : muted);
    }
}

// Для игрока и наблюдателя карта одна и та же. Меняются подписи и подсказки,
// а запрет отправлять движение проверяется также в Session и на сервере.
void matchScreen(sf::RenderTarget& t, const sf::Font& f, const Match& m, int ownId, int room, bool watch) {
    label(t, f, watch ? L"Режим зрителя" : L"Матч", 44, 86, 39, ink, true);
    label(t, f, L"Комната № " + std::to_wstring(room), 588, 100, 16, muted);
    box(t, {44, 155, 496, 376}, boardBase);
    board(t, 52, 163, 24, m);
    const auto seconds = m.remainingMs / 1000 + (m.remainingMs % 1000 != 0);
    std::wostringstream clock;
    clock << std::setfill(L'0') << std::setw(2) << seconds / 60 << L":" << std::setw(2) << seconds % 60;
    label(t, f, L"До конца раунда", 588, 155, 16, muted);
    label(t, f, clock.str(), 588, 178, 39, ink, true);
    box(t, {588, 243, 279, 1}, line);
    for (int i = 0; i < 2; ++i) {
        const auto& p = m.players[i];
        float y = 258.f + i * 42;
        box(t, {589, y + 9, 14, 14}, colors[i + 1]);
        label(t, f, displayText(p.name) + (p.id == ownId ? L"  (вы)" : L""), 615, y, 16, ink, false, 184);
        label(t, f, std::to_wstring(p.score), 819, y - 1, 18, ink, true);
    }
    label(t, f, watch ? L"Прямая трансляция" : L"WASD или стрелки", 588, 361, 18, accent, true);
    label(t, f, watch ? L"Управление отключено" : L"Отпустите клавишу для остановки", 588, 391, 15, muted);
}

// winner содержит ID победителя. Для зрителя ищем имя по ID, для игрока
// сравниваем с собственным ID. При досрочном выходе показываем причину прерывания.
void resultScreen(sf::RenderTarget& t, const sf::Font& f, const Session& s) {
    const auto& m = s.match;
    label(t, f, L"Результат", 44, 86, 40, ink, true);
    const wchar_t* outcome = m.reason != "timeout"    ? L"Матч прерван"
                             : m.winner == 0          ? L"Ничья"
                             : m.winner == s.playerId ? L"Вы победили"
                                                      : L"Победил соперник";
    box(t, {44, 160, 840, 184}, boardBase);
    if (s.spectator && m.winner != 0 && m.reason == "timeout") {
        auto winner = m.players[0].id == m.winner ? 0 : 1;
        label(t, f, L"Победитель — " + displayText(m.players[winner].name), 68, 176, 32, paper, true, 780);
    } else
        label(t, f, outcome, 68, 176, 32, paper, true);
    for (int i = 0; i < 2; ++i) {
        float y = 241.f + i * 45;
        box(t, {71, y + 7, 15, 15}, colors[i + 1]);
        label(t, f, displayText(m.players[i].name), 101, y - 2, 20, paper, false, 520);
        label(t, f, std::to_wstring(m.players[i].score), 735, y - 4, 23, colors[i + 1], true);
    }
    const wchar_t* reason = m.reason == "leave"        ? L"Игрок покинул матч"
                            : m.reason == "disconnect" ? L"Соединение с игроком потеряно"
                                                       : L"Время раунда истекло";
    label(t, f, sf::String(reason) + (m.ranked ? L" · Результат в рейтинге" : L" · Без записи в рейтинг"), 44,
          355, 17, muted);
}

void scoresScreen(sf::RenderTarget& t, const sf::Font& f, const Session& s) {
    label(t, f, L"Рейтинг", 44, 82, 38, ink, true);
    label(t, f, L"Десять лучших результатов", 45, 134, 16, muted);
    label(t, f, L"Игрок", 92, 168, 15, muted, true);
    label(t, f, L"Клетки", 451, 168, 15, muted, true);
    label(t, f, L"Матч", 543, 168, 15, muted, true);
    label(t, f, L"Время (UTC)", 657, 168, 15, muted, true);
    if (s.scoresPending || s.scores.empty()) {
        label(t, f, s.scoresPending ? L"Получение рейтинга…" : L"Завершённых матчей пока нет.", 64, 218, 19,
              muted);
        return;
    }
    for (std::size_t i = 0; i < s.scores.size(); ++i) {
        const auto& row = s.scores[i];
        float y = 197.f + i * 25;
        if (i % 2 == 0)
            box(t, {44, y - 1, 840, 25}, white);
        label(t, f, std::to_wstring(i + 1), 52, y, 15, accent, true);
        label(t, f, displayText(row.name), 92, y, 16, ink, false, 342);
        label(t, f, std::to_wstring(row.points), 453, y, 16, ink, true);
        label(t, f, displayText(row.matchId), 543, y, 15, muted, false, 103);
        auto date = row.achievedAt;
        if (date.size() == 20 && date[10] == 'T' && date.back() == 'Z') {
            date[10] = ' ';
            date.pop_back();
        }
        label(t, f, displayText(date), 657, y, 15, muted, false, 218);
    }
}

// У лобби и комнаты раздельные истории. Черновик хранится в форме до отправки,
// а в историю текст попадает из сообщения CHAT, которое прислал сервер.
void chatScreen(sf::RenderTarget& t, const sf::Font& f, const ViewState& v, const Session& s) {
    const bool room = s.phase == Phase::Room;
    label(t, f, room ? L"Чат комнаты" : L"Чат лобби", 44, 84, 39, ink, true);
    label(t, f, room ? L"Сообщения участникам комнаты" : L"Сообщения игрокам в лобби", 44, 141, 16, muted);
    box(t, {44, 184, 840, 179}, white);
    const auto& history = room ? s.roomChat : s.lobbyChat;
    std::vector<sf::String> lines;
    for (const auto& message : history) {
        sf::String part;
        float width = 0;
        for (auto ch : displayText(message)) {
            const float advance = f.getGlyph(ch, 16, false).advance;
            if (!part.isEmpty() && width + advance > 780) {
                lines.push_back(std::move(part));
                part.clear();
                width = 0;
            }
            part += ch;
            width += advance;
        }
        if (!part.isEmpty())
            lines.push_back(part);
    }
    if (lines.empty())
        label(t, f, L"Сообщений пока нет.", 64, 203, 17, muted);
    const int first = std::max(0, int(lines.size()) - 6);
    for (int i = first; i < int(lines.size()); ++i)
        label(t, f, lines[i], 64, 193.f + 25 * (i - first), 16);
    field(t, f, v, 0, L"Сообщение", v.draft, L"Введите сообщение");
}

void achievements(sf::RenderTarget& t, const sf::Font& f, const ViewState& v, const Session& s) {
    label(t, f, L"Достижения", 44, 86, 39, ink, true);
    if (s.awardsPending || s.awards.empty()) {
        if (s.error.empty())
            label(t, f, s.awardsPending ? L"Получение достижений…" : L"Пока нет полученных наград.", 44, 155,
                  17, muted);
        return;
    }
    const int first = std::min(v.awardPage, (int(s.awards.size()) - 1) / 4) * 4;
    for (int i = first; i < int(s.awards.size()) && i < first + 4; ++i) {
        float y = 172.f + (i - first) * 64;
        box(t, {44, y, 840, 53}, white);
        label(t, f, displayText(s.awards[i]), 64, y + 11, 19, ink, true, 640);
        label(t, f, L"Получено", 744, y + 13, 16, accent);
    }
}

void account(sf::RenderTarget& t, const sf::Font& f, const ViewState& v) {
    label(t, f, v.registration ? L"Регистрация" : L"Вход в аккаунт", 44, 86, 39, ink, true);
    label(t, f,
          L"TLS · " + v.fields[Host] + L":" + v.accountPort(),
          44, 144, 16, muted, false, 835);
    field(t, f, v, 0, L"Логин", v.login);
    field(t, f, v, 1, L"Пароль", std::wstring(v.password.getSize(), L'•'));
}

} // namespace

// Сначала выводим содержимое страницы, затем элементы управления и уведомления.
// На отрисовку переданы константные ссылки. Сетевые данные изменяет сеанс.
void drawScreen(sf::RenderWindow& w, const sf::Font& f, const ViewState& v, const Session& s) {
    w.clear(paper);
    box(w, {44, 25, 10, 10}, accent);
    box(w, {56, 25, 10, 10}, coral);
    box(w, {44, 37, 10, 10}, mint);
    box(w, {56, 37, 10, 10}, ink);
    label(w, f, L"Paint the Floor", 80, 18, 22, ink, true);
    label(w, f, displayText(s.syncing() ? "Синхронизация поля…" : s.status()), 590, 24, 16, muted, false,
          300);
    box(w, {44, 69, 840, 1}, line);
    switch (v.screen) {
        case Screen::Connect:
            connectScreen(w, f, v);
            break;
        case Screen::Lobby:
            lobbyScreen(w, f, v, s);
            break;
        case Screen::Room:
            roomScreen(w, f, s);
            break;
        case Screen::Match:
            matchScreen(w, f, s.match, s.playerId, s.roomId, false);
            break;
        case Screen::Watch:
            matchScreen(w, f, s.match, 0, s.roomId, true);
            break;
        case Screen::Result:
            resultScreen(w, f, s);
            break;
        case Screen::Scores:
            scoresScreen(w, f, s);
            break;
        case Screen::Chat:
            chatScreen(w, f, v, s);
            break;
        case Screen::Achievements:
            achievements(w, f, v, s);
            break;
        case Screen::Account:
            account(w, f, v);
            break;
    }
    auto mouse = w.mapPixelToCoords(sf::Mouse::getPosition(w));
    auto actions = buttons(v, s);
    for (int i = 0; i < int(actions.size()); ++i) {
        const auto& b = actions[i];
        const auto r = b.bounds;
        bool active = b.enabled && (r.contains(mouse) || v.focus == fieldCount(v.screen) + i);
        box(w, r, !b.enabled ? line : i == 0 ? (active ? ink : accent) : (active ? accent : line));
        if (i != 0 || !b.enabled)
            box(w, {r.left + 1, r.top + 1, r.width - 2, r.height - 2}, paper);
        sf::Text text(b.label, f, 16);
        text.setStyle(sf::Text::Bold);
        text.setFillColor(!b.enabled ? muted : i == 0 ? white : ink);
        auto size = text.getLocalBounds();
        text.setPosition(std::round(r.left + (r.width - size.width) / 2 - size.left),
                         std::round(r.top + (r.height - size.height) / 2 - size.top));
        w.draw(text);
    }
    const bool playing = v.screen == Screen::Match || v.screen == Screen::Watch;
    const float noteY = v.screen == Screen::Connect ? 369.f : playing ? 484.f : 515.f;
    const float noteX = playing ? 588.f : 44.f;
    const float noteWidth = playing ? 300.f : 825.f;
    if (!s.error.empty())
        label(w, f, displayText(s.error), noteX, noteY, 15, warn, false, noteWidth);
    else if (!s.newAward.empty())
        label(w, f, L"Награда — " + displayText(s.newAward), noteX, noteY, 15, accent, true, noteWidth);
    else
        label(w, f, v.notice, 44, noteY, 15, accent, false, 825);
    box(w, {44, 550, 840, 1}, line);
    label(w, f,
          v.screen == Screen::Match ? L"WASD / стрелки — движение     Esc — покинуть матч"
                                    : L"Tab — выбор     Enter — действие     Esc — назад",
          44, 565, 14, muted);
    w.display();
}

} // namespace client
