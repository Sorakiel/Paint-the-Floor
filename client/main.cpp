#include "network.hpp"
#include "mock_transport.hpp"
#include "screens.hpp"

#include <SFML/Window/Clipboard.hpp>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>

namespace {
using namespace client;

// Поля формы используют символы SFML. На границе с протоколом кодируем их
// в UTF-8, чтобы сервер получил тот же текст, включая кириллицу.
std::string utf8(const sf::String& value) {
    const auto bytes = value.toUtf8();
    return {bytes.begin(), bytes.end()};
}

bool loadFont(sf::Font& font) {
#ifdef _WIN32
    const char* windows = std::getenv("WINDIR");
    const auto dir = std::filesystem::path(windows ? windows : "C:/Windows") / "Fonts";
    const std::filesystem::path paths[] = {dir / "segoeui.ttf", dir / "arial.ttf", dir / "tahoma.ttf"};
#elif defined(__APPLE__)
    const std::filesystem::path paths[] = {"/System/Library/Fonts/Supplemental/Arial.ttf"};
#else
    const std::filesystem::path paths[] = {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                           "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"};
#endif
    for (const auto& path : paths) {
        std::error_code error;
        if (std::filesystem::is_regular_file(path, error) && font.loadFromFile(path.string()))
            return true;
    }
    return false;
}

// У каждой фазы есть основной экран. Например, из рейтинга возвращаемся
// в лобби или к итогу в зависимости от текущего состояния сеанса.
Screen home(Phase p) {
    switch (p) {
        case Phase::Offline:
        case Phase::Connecting:
            return Screen::Connect;
        case Phase::Lobby:
            return Screen::Lobby;
        case Phase::Room:
            return Screen::Room;
        case Phase::Match:
            return Screen::Match;
        case Phase::Result:
            return Screen::Result;
    }
    return Screen::Connect;
}

const char* directionFor(sf::Keyboard::Key key) {
    using K = sf::Keyboard;
    switch (key) {
        case K::Up:
        case K::W:
            return "up";
        case K::Down:
        case K::S:
            return "down";
        case K::Left:
        case K::A:
            return "left";
        case K::Right:
        case K::D:
            return "right";
        default:
            return nullptr;
    }
}

class ClientWindow {
  public:
    explicit ClientWindow(Transport& transport) : session_(transport) {}

    // За кадр обрабатываем события окна, затем читаем сеть и рисуем обновлённую модель.
    // Любой из первых двух шагов может сменить фазу, поэтому следим за ней после обоих.
    void run(sf::RenderWindow& window, const sf::Font& font) {
        while (window.isOpen()) {
            sf::Event event{};
            while (window.isOpen() && window.pollEvent(event)) {
                handle(event, window);
                followSession();
            }
            if (!window.isOpen())
                break;
            session_.poll();
            followSession();
            drawScreen(window, font, view_, session_);
        }
        session_.disconnect();
    }

  private:
    Session session_;
    ViewState view_;
    Phase previous_ = Phase::Offline;
    std::vector<sf::Keyboard::Key> held_;

    // Смена страницы сбрасывает состояние редактирования. В частности, пароль
    // не должен оставаться в форме после перехода на другой экран.
    void page(Screen screen) {
        view_.password.clear();
        view_.draft.clear();
        view_.notice.clear();
        view_.screen = screen;
        view_.focus = screen == Screen::Match ? -1 : 0;
        view_.selectAll = false;
    }

    // Если фаза осталась прежней, сохраняем открытый пользователем экран. Иначе
    // обычное обновление списка комнат могло бы закрыть чат или рейтинг.
    void followSession() {
        if (previous_ == session_.phase)
            return;
        if (session_.phase == Phase::Lobby)
            view_.page = 0;
        previous_ = session_.phase;
        held_.clear();
        page(session_.spectator && previous_ == Phase::Match ? Screen::Watch : home(previous_));
    }

    void back() {
        switch (view_.screen) {
            case Screen::Lobby:
                session_.disconnect();
                break;
            case Screen::Room:
            case Screen::Match:
            case Screen::Watch:
                session_.leaveRoom();
                break;
            case Screen::Result:
                session_.returnToLobby();
                break;
            case Screen::Connect:
                if (session_.phase == Phase::Connecting)
                    session_.disconnect();
                break;
            default:
                page(home(session_.phase));
                break;
        }
    }

    void post() {
        if (view_.draft.isEmpty())
            return;
        session_.post(utf8(view_.draft));
        view_.draft.clear();
        view_.selectAll = false;
        view_.focus = 0;
    }

    // Для аккаунта используем защищённый порт. Значение в поле обычного подключения
    // оставляем без изменений, чтобы после выхода можно было снова войти гостем.
    void accountSubmit() {
        if (view_.login.isEmpty() || view_.password.isEmpty()) {
            view_.notice = L"Заполните логин и пароль.";
            return;
        }
        try {
            const auto endpoint = parseEndpoint(utf8(view_.fields[Host]), utf8(view_.accountPort()));
            session_.authenticate(endpoint, utf8(view_.login), utf8(view_.password), view_.registration);
        } catch (const std::invalid_argument& e) {
            session_.error = e.what();
        }
        view_.password.clear();
    }

    // Мышь и клавиатура выбирают действия из одного набора кнопок. Здесь действия
    // интерфейса превращаются в переходы между страницами или команды Session.
    void act(const Button& button) {
        if (!button.enabled)
            return;
        session_.error.clear();
        session_.newAward.clear();
        view_.notice.clear();
        switch (button.action) {
            case Action::Connect:
                try {
                    const auto ep = parseEndpoint(utf8(view_.fields[Host]), utf8(view_.fields[Port]));
                    session_.connect(ep, utf8(view_.fields[Nickname]));
                } catch (const std::invalid_argument& e) {
                    session_.error = e.what();
                }
                break;
            case Action::Disconnect:
                session_.disconnect();
                break;
            case Action::Back:
                back();
                break;
            case Action::Create:
                session_.createRoom();
                break;
            case Action::Join:
                session_.joinRoom(button.room);
                break;
            case Action::Ready:
                session_.toggleReady();
                break;
            case Action::Leave:
                session_.leaveRoom();
                break;
            case Action::Refresh:
                session_.refreshRooms();
                break;
            case Action::Prev:
                if (view_.screen == Screen::Achievements)
                    --view_.awardPage;
                else
                    --view_.page;
                view_.focus = 0;
                break;
            case Action::Next:
                if (view_.screen == Screen::Achievements)
                    ++view_.awardPage;
                else
                    ++view_.page;
                view_.focus = 0;
                break;
            case Action::Scores:
                page(Screen::Scores);
                session_.requestScores();
                break;
            case Action::Chat:
                page(Screen::Chat);
                break;
            case Action::Post:
                post();
                break;
            case Action::Watch:
                session_.watch(button.room);
                break;
            case Action::Achievements:
                view_.awardPage = 0;
                session_.requestAwards();
                page(Screen::Achievements);
                break;
            case Action::Account:
                view_.registration = false;
                view_.login = view_.fields[Nickname];
                page(Screen::Account);
                break;
            case Action::AccountSubmit:
                accountSubmit();
                break;
            case Action::AccountSwitch:
                view_.registration = !view_.registration;
                page(Screen::Account);
                break;
        }
    }

    // Текст вводится символами, а не физическими кодами клавиш. Это сохраняет
    // раскладку пользователя. Ограничения в байтах проверяются при отправке.
    void text(const sf::String& input) {
        auto& value = fieldValue(view_, view_.focus);
        for (auto ch : input) {
            if (ch < 32 || (ch >= 127 && ch < 160) || (ch >= 0xD800 && ch <= 0xDFFF) || ch > 0x10FFFF)
                continue;
            if (view_.selectAll) {
                value.clear();
                view_.selectAll = false;
            }
            if (value.getSize() < (view_.screen == Screen::Chat ? 160u : 254u))
                value += ch;
            session_.error.clear();
            view_.notice.clear();
        }
    }

    // Приоритет у последней нажатой клавиши. Если удерживать вправо, нажать вверх
    // и отпустить вверх, снова пойдём вправо. Пустой список означает остановку.
    void movement(sf::Keyboard::Key key, bool pressed) {
        auto it = std::find(held_.begin(), held_.end(), key);
        if (pressed && it == held_.end())
            held_.push_back(key);
        if (!pressed && it != held_.end())
            held_.erase(it);
        session_.move(held_.empty() ? "stop" : directionFor(held_.back()));
    }

    void handle(const sf::Event& e, sf::RenderWindow& window) {
        if (e.type == sf::Event::Closed) {
            window.close();
            return;
        }
        // После переключения окна событие отпускания клавиши может не дойти.
        // Явно останавливаем игрока, чтобы сервер не продолжил движение.
        if (e.type == sf::Event::LostFocus) {
            held_.clear();
            session_.move("stop");
            return;
        }
        if (e.type != sf::Event::KeyPressed && e.type != sf::Event::KeyReleased &&
            e.type != sf::Event::TextEntered && e.type != sf::Event::MouseButtonPressed)
            return;
        if (view_.screen == Screen::Match &&
            (e.type == sf::Event::KeyPressed || e.type == sf::Event::KeyReleased) &&
            directionFor(e.key.code)) {
            movement(e.key.code, e.type == sf::Event::KeyPressed);
            return;
        }
        int fields = fieldCount(view_.screen);
        auto actions = buttons(view_, session_);
        const int count = fields + static_cast<int>(actions.size());
        if (view_.focus >= count)
            view_.focus = 0;
        bool editing = view_.focus >= 0 && view_.focus < fields;
        if (e.type == sf::Event::MouseButtonPressed && e.mouseButton.button == sf::Mouse::Left) {
            auto pos = window.mapPixelToCoords({e.mouseButton.x, e.mouseButton.y});
            for (int i = 0; i < fields; ++i) {
                if (fieldBounds(view_.screen, i).contains(pos)) {
                    view_.focus = i;
                    view_.selectAll = false;
                    return;
                }
            }
            for (const auto& action : actions)
                if (action.bounds.contains(pos)) {
                    act(action);
                    return;
                }
        } else if (e.type == sf::Event::TextEntered && editing) {
            text(sf::String(e.text.unicode));
        } else if (e.type == sf::Event::KeyReleased && e.key.code == sf::Keyboard::Enter &&
                   view_.focus >= 0) {
            act(actions[editing ? 0 : view_.focus - fields]);
        } else if (e.type == sf::Event::KeyPressed) {
            auto key = e.key.code;
            if (key == sf::Keyboard::Tab) {
                for (int i = 0; i < count; ++i) {
                    view_.focus = (view_.focus + (e.key.shift ? count - 1 : 1)) % count;
                    if (view_.focus < fields || actions[view_.focus - fields].enabled)
                        break;
                }
                view_.selectAll = false;
            } else if (key == sf::Keyboard::Escape)
                back();
            else if (editing && e.key.control && key == sf::Keyboard::A)
                view_.selectAll = true;
            else if (editing && e.key.control && key == sf::Keyboard::V)
                text(sf::Clipboard::getString());
            else if (editing && key == sf::Keyboard::Backspace) {
                auto& value = fieldValue(view_, view_.focus);
                if (view_.selectAll)
                    value.clear();
                else if (!value.isEmpty())
                    value.erase(value.getSize() - 1);
                view_.selectAll = false;
                view_.notice.clear();
                session_.error.clear();
            }
        }
    }
};

} // namespace

// Транспорт выбирается один раз при запуске. И с --mock, и с реальным сервером
// дальше работают одни и те же ClientWindow и Session.
int main(int argc, char** argv) {
    sf::Font font;
    if (!loadFont(font)) {
        std::cerr << "Could not load a system font for the client window.\n";
        return 1;
    }
    sf::RenderWindow window(sf::VideoMode(928, 608), "Paint the Floor",
                            sf::Style::Titlebar | sf::Style::Close);
    window.setFramerateLimit(60);
    std::unique_ptr<client::Transport> transport;
    if (argc == 2 && std::string(argv[1]) == "--mock")
        transport = std::make_unique<client::MockTransport>();
    else
        transport = std::make_unique<client::Network>();
    ClientWindow app(*transport);
    app.run(window, font);
}
