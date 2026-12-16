#include "session.hpp"
#include "message_reader.hpp"

#include <algorithm>
#include <utility>

namespace client {
namespace {

// Порядок игроков определяет цвета поля. Сверяем номер цвета с позицией записи
// и проверяем координаты до использования в отрисовке.
std::array<Player, 2> readPlayers(MessageReader& in) {
    std::array<Player, 2> players;
    for (int color = 1; color <= 2; ++color) {
        auto& p = players[color - 1];
        p.id = in.number(1);
        p.name = in.name();
        in.number(color, color);
        p.x = in.number(0, boardWidth - 1);
        p.y = in.number(0, boardHeight - 1);
        p.score = in.number(0, cellCount);
    }
    requireField(players[0].id != players[1].id);
    return players;
}

} // namespace

// Полностью сбрасываем состояние подключения. При следующем входе сервер может
// выдать другой ID, поэтому старые комнаты и данные профиля больше не актуальны.
void Session::disconnect() {
    transport_.close();
    phase = Phase::Offline;
    playerId = roomId = sequence_ = 0;
    roomPending = scoresPending = syncing_ = resultOffline = false;
    watchPending_ = 0;
    spectator = authenticated = loginPending_ = awardsPending = false;
    lobbyChat.clear();
    roomChat.clear();
    awards.clear();
    newAward.clear();
    nickname.clear();
    rooms.clear();
    members.clear();
    scores.clear();
    match = {};
    direction_ = "stop";
    error.clear();
}

void Session::connect(const Endpoint& endpoint, const std::string& nickname) {
    disconnect();
    const auto hello = makeHello(nickname);
    try {
        this->nickname = nickname;
        transport_.open(endpoint);
        phase = Phase::Connecting;
        send(hello);
    } catch (const std::exception& e) {
        disconnect();
        error = e.what();
    }
}

// Используем правила проверки обычного ника и отдельное TLS-подключение.
// Первой командой будет LOGIN или REGISTER. Вход подтверждает только WELCOME.
void Session::authenticate(const Endpoint& endpoint, const std::string& login, const std::string& password,
                           bool signup) {
    disconnect();
    try {
        makeHello(login);
        if (password.size() < 8 || password.size() > 128 || password.find_first_of("\r\n") != std::string::npos)
            throw std::invalid_argument("Введите пароль длиной от 8 до 128 байт.");
        transport_.openSecure(endpoint);
        nickname = login;
        phase = Phase::Connecting;
        loginPending_ = true;
        std::ostringstream command;
        command << (signup ? "REGISTER 1 " : "LOGIN 1 ") << std::quoted(login) << ' '
                << std::quoted(password);
        send(command.str());
    } catch (const std::exception& e) {
        disconnect();
        error = e.what();
    }
}

// WATCH ещё не делает клиента зрителем. Запоминаем комнату до прихода снимка,
// чтобы случайное обновление другого матча не переключило экран.
void Session::watch(int id) {
    if (phase != Phase::Lobby || roomPending || id <= 0)
        return;
    watchPending_ = id;
    roomCommand("WATCH " + std::to_string(id));
}

// В лобби roomId равен нулю. Сообщение появится в истории после ответа сервера,
// поэтому локальное добавление здесь показало бы отправителю две копии.
void Session::post(const std::string& message) {
    if ((phase != Phase::Lobby && phase != Phase::Room) || message.empty() || message.size() > 640 ||
        message.find_first_of("\r\n") != std::string::npos)
        return;
    std::ostringstream out;
    out << "CHAT " << roomId << ' ' << std::quoted(message);
    send(out.str());
}

void Session::requestAwards() {
    if (phase == Phase::Lobby && !awardsPending) {
        awardsPending = true;
        send("ACHIEVEMENTS");
    }
}

void Session::send(const std::string& body) {
    try {
        transport_.send(body);
    } catch (const std::exception& e) {
        disconnect();
        error = e.what();
    }
}

void Session::poll() {
    if (phase == Phase::Offline || resultOffline)
        return;
    try {
        if (syncing_ && std::chrono::steady_clock::now() >= syncDeadline_)
            throw std::runtime_error("Сервер не прислал снимок поля.");
        // За один вызов обрабатываем ограниченное число ответов. Даже при непрерывном
        // потоке пакетов окно должно успевать читать клавиатуру и рисовать кадры.
        for (int i = 0; i < 64 && phase != Phase::Offline; ++i) {
            auto msg = transport_.poll();
            if (phase == Phase::Match && transport_.needsSnapshot())
                resync();
            if (!msg || phase == Phase::Offline)
                break;
            receive(*msg);
        }
    } catch (const std::exception& e) {
        // Если итог уже получен, разрыв связи не должен скрывать счёт. Дальше пользователь
        // может вернуться к подключению, а запросить рейтинг по закрытому сокету нельзя.
        if (phase == Phase::Result) {
            transport_.close();
            resultOffline = true;
            scoresPending = false;
        } else {
            disconnect();
        }
        error = e.what();
    }
}

void Session::lobby() {
    transport_.endMatch();
    phase = Phase::Lobby;
    spectator = false;
    roomChat.clear();
    watchPending_ = 0;
    roomId = 0;
    members.clear();
    roomPending = syncing_ = false;
    direction_ = "stop";
    refreshRooms();
}

void Session::refreshRooms() {
    if (phase == Phase::Lobby)
        send("LIST_ROOMS");
}

// До подтверждения операции с комнатой блокируем повторный запрос. Например,
// двойной щелчок по кнопке создания не должен отправить две команды.
void Session::roomCommand(const std::string& body) {
    if (roomPending)
        return;
    error.clear();
    roomPending = true;
    send(body);
}

void Session::createRoom() {
    if (phase == Phase::Lobby)
        roomCommand("CREATE_ROOM");
}
void Session::joinRoom(int id) {
    if (phase == Phase::Lobby && id > 0)
        roomCommand("JOIN_ROOM " + std::to_string(id));
}

void Session::toggleReady() {
    if (phase != Phase::Room)
        return;
    for (const auto& member : members) {
        if (member.id == playerId) {
            roomCommand(member.ready ? "READY 0" : "READY 1");
            return;
        }
    }
}

void Session::leaveRoom() {
    if (phase == Phase::Room || phase == Phase::Match)
        roomCommand("LEAVE_ROOM");
}

void Session::returnToLobby() {
    if (resultOffline)
        disconnect();
    else if (phase == Phase::Result)
        lobby();
}

void Session::requestScores() {
    if (resultOffline || (phase != Phase::Lobby && phase != Phase::Result))
        return;
    scoresPending = true;
    send("TOP_SCORES");
}

// Сервер запоминает направление до следующей команды. Отправляем только смену
// направления, включая stop, и присваиваем ей очередной номер независимо от транспорта.
void Session::move(const std::string& direction) {
    if (phase != Phase::Match || spectator || roomPending || direction_ == direction)
        return;
    direction_ = direction;
    send("INPUT " + std::to_string(++sequence_) + " " + direction);
}

// Пропуск дельты оставляет часть клеток неизвестной. Отправляем один SYNC
// и ждём полный снимок с ограничением времени в poll().
void Session::resync() {
    if (syncing_)
        return;
    syncing_ = true;
    syncDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    send("SYNC");
}

void Session::receive(const std::string& body) {
    MessageReader in(body);
    const auto type = in.word();
    // ERROR является ответом сервера. При входе он завершает попытку подключения,
    // а в действующем сеансе освобождает ожидающие команды для повторной попытки.
    if (type == "ERROR") {
        const auto code = in.word();
        const auto detail = in.text();
        requireField(code.size() <= 64 && detail.size() <= 512);
        in.end();
        if (phase == Phase::Connecting)
            disconnect();
        roomPending = scoresPending = syncing_ = awardsPending = false;
        watchPending_ = 0;
        error = code == "UNKNOWN_TYPE" ? "Сервер пока не поддерживает эту функцию." : code + ": " + detail;
        return;
    }
    if (phase == Phase::Connecting) {
        playerId = readWelcome(body);
        authenticated = loginPending_;
        loginPending_ = false;
        lobby();
        return;
    }
    // UDP подключаем только к уже начатому матчу. Идентификаторы комнаты и матча
    // защищают от запоздалого предложения для предыдущей игры.
    if (type == "UDP_OFFER") {
        int room = in.number(1);
        auto id = in.matchId();
        int port = in.number(1, 65535);
        auto token = in.word();
        in.end();
        if (phase == Phase::Match && room == roomId && id == match.id && token.size() >= 16 &&
            token.size() <= 128)
            transport_.offerUdp(port, token);
        return;
    }
    if (type == "CHAT") {
        int room = in.number();
        auto author = in.name();
        auto message = in.text();
        in.end();
        if (room != roomId || (room == 0 && phase != Phase::Lobby) || message.size() > 640)
            return;
        auto& history = room ? roomChat : lobbyChat;
        history.push_back(author + ": " + message);
        if (history.size() > 32)
            history.erase(history.begin());
        return;
    }
    // Ответ со списком заменяет содержимое профиля. Одиночное уведомление добавляет
    // только новую награду и передаёт её название интерфейсу.
    if (type == "ACHIEVEMENTS_RESULT" || type == "ACHIEVEMENT") {
        const bool update = type == "ACHIEVEMENT";
        const int count = update ? 1 : in.number(0, 64);
        if (!update) {
            awards.clear();
            awardsPending = false;
        }
        for (int i = 0; i < count; ++i) {
            auto name = in.text();
            requireField(!name.empty() && name.size() <= 256);
            if (awards.size() < 64 && std::find(awards.begin(), awards.end(), name) == awards.end()) {
                awards.push_back(name);
                if (update)
                    newAward = name;
            }
        }
        in.end();
        return;
    }
    // Собираем список отдельно и заменяем видимые данные после проверки всего ответа.
    // Так интерфейс не увидит половину списка при ошибке в последней записи.
    if (type == "ROOM_LIST") {
        const int count = in.number(0, 63);
        std::vector<RoomInfo> list;
        for (int i = 0; i < count; ++i) {
            const int id = in.number(1), n = in.number(0, 2);
            const auto status = in.word();
            requireField(status == "playing" || status == "waiting");
            list.push_back({id, n, status == "playing"});
        }
        in.end();
        rooms = std::move(list);
        return;
    }
    if (type == "ROOM_STATE") {
        const int room = in.number(1), n = in.number(1, 2);
        std::vector<Member> list;
        for (int i = 0; i < n; ++i)
            list.push_back({in.number(1), in.name(), in.number(0, 1) != 0});
        in.end();
        if (phase != Phase::Lobby && !(phase == Phase::Room && room == roomId))
            return;
        requireField(
            std::any_of(list.begin(), list.end(), [&](const Member& m) { return m.id == playerId; }));
        members = std::move(list);
        roomId = room;
        phase = Phase::Room;
        roomPending = false;
        return;
    }
    if (type == "ROOM_LEFT") {
        const int room = in.number(1);
        in.end();
        if ((phase == Phase::Room || spectator) && room == roomId)
            lobby();
        return; // При выходе из матча MATCH_RESULT уже открыл экран итога.
    }
    if (type == "TOP_SCORES_RESULT") {
        const int count = in.number(0, 10);
        std::vector<Score> list;
        for (int i = 0; i < count; ++i)
            list.push_back({in.text(), in.number(0, cellCount), in.matchId(), in.text()});
        in.end();
        scores = std::move(list);
        scoresPending = false;
        return;
    }

    if (type != "MATCH_START" && type != "MATCH_SNAPSHOT" && type != "MATCH_DELTA" && type != "MATCH_RESULT")
        return;

    const int room = in.number(1);
    const auto id = in.matchId();
    const int tick = in.number();
    // Обычный игрок уже в комнате. Для зрителя первый MATCH_SNAPSHOT одновременно
    // подтверждает WATCH и передаёт состояние идущего матча.
    const bool enteringWatch = phase == Phase::Lobby && type == "MATCH_SNAPSHOT" && room == watchPending_;
    if (!enteringWatch && room != roomId)
        return;
    if (type == "MATCH_START") {
        if (phase != Phase::Room)
            return;
    } else if (!enteringWatch && (phase != Phase::Match || id != match.id || tick < match.tick))
        return;

    // Полный снимок содержит каждую клетку. Сначала проверяем размеры, игроков
    // и все цвета во временном Match, затем заменяем прежнюю карту целиком.
    if (type == "MATCH_START" || type == "MATCH_SNAPSHOT") {
        Match next;
        next.roomId = room;
        next.id = id;
        next.tick = tick;
        next.remainingMs = in.number();
        in.number(boardWidth, boardWidth);
        in.number(boardHeight, boardHeight);
        in.number(1); // Длительность серверного тика в миллисекундах.
        const auto cells = in.word();
        requireField(cells.size() == cellCount);
        for (int i = 0; i < cellCount; ++i) {
            requireField(cells[i] >= '0' && cells[i] <= '2');
            next.cells[i] = cells[i] - '0';
        }
        next.players = readPlayers(in);
        in.end();
        if (enteringWatch) {
            spectator = true;
            watchPending_ = 0;
            roomId = room;
            roomPending = false;
        }
        match = std::move(next);
        // При SYNC продолжается тот же матч. Если обнулить счётчик ввода, сервер
        // может принять следующую команду за повтор уже обработанной.
        if (type == "MATCH_START") {
            sequence_ = 0;
            direction_ = "stop";
            roomPending = false;
        }
        syncing_ = false;
        phase = Phase::Match;
        return;
    }
    // Дельта описывает изменения относительно предыдущего тика. Дубликат пропускаем,
    // а при разрыве последовательности ждём снимок, даже если пришли новые дельты.
    if (type == "MATCH_DELTA") {
        if (tick == match.tick || syncing_)
            return;
        if (tick - match.tick != 1) {
            resync();
            return;
        }
        const int remaining = in.number(), count = in.number(0, cellCount);
        std::vector<std::pair<int, int>> changes;
        for (int i = 0; i < count; ++i) {
            const int x = in.number(0, boardWidth - 1), y = in.number(0, boardHeight - 1);
            changes.emplace_back(y * boardWidth + x, in.number(0, 2));
        }
        // Разбор игроков тоже может завершиться ошибкой. Записываем изменения клеток
        // лишь после успешной проверки всех полей сообщения.
        auto players = readPlayers(in);
        in.end();
        for (const auto& cell : changes)
            match.cells[cell.first] = cell.second;
        match.players = std::move(players);
        transport_.acceptedTick();
        match.tick = tick;
        match.remainingMs = remaining;
        return;
    }

    // До этой точки дошёл MATCH_RESULT. Победителя и признак записи в рейтинг
    // сообщает сервер. Последняя UDP-дельта могла задержаться, поэтому берём итоговые очки из ответа.
    const auto reason = in.word();
    requireField(reason == "timeout" || reason == "disconnect" || reason == "leave");
    const int winner = in.number();
    const bool ranked = in.number(0, 1) != 0;
    auto players = readPlayers(in);
    in.end();
    requireField(winner == 0 || winner == players[0].id || winner == players[1].id);
    match.players = std::move(players);
    match.tick = tick;
    match.reason = reason;
    match.winner = winner;
    match.ranked = ranked;
    if (reason == "timeout")
        match.remainingMs = 0;
    transport_.endMatch();
    phase = Phase::Result;
    roomId = 0;
    members.clear();
    roomPending = syncing_ = false;
}

} // namespace client
