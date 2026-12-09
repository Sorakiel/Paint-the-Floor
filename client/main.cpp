#include "mock_transport.hpp"
#include "screens.hpp"

#include <SFML/Window/Clipboard.hpp>
#include <cstdlib>
#include <filesystem>
#include <iostream>

namespace {
using namespace client;

std::string utf8(const sf::String& value) {
    const auto bytes = value.toUtf8();
    return {bytes.begin(), bytes.end()};
}

bool loadFont(sf::Font& font) {
#ifdef _WIN32
    const char* windows = std::getenv("WINDIR");
    const auto dir = std::filesystem::path(windows ? windows : "C:/Windows") / "Fonts";
    const std::filesystem::path paths[] = {dir/"segoeui.ttf", dir/"arial.ttf", dir/"tahoma.ttf"};
#elif defined(__APPLE__)
    const std::filesystem::path paths[] = {"/System/Library/Fonts/Supplemental/Arial.ttf"};
#else
    const std::filesystem::path paths[] = {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                           "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"};
#endif
    for (const auto& path : paths) {
        std::error_code error;
        if (std::filesystem::is_regular_file(path, error) && font.loadFromFile(path.string())) return true;
    }
    return false;
}

void goTo(ViewState& state, Screen page) {
    state.screen = page;
    state.focus = 0;
    state.selectAll = false;
    state.error.clear();
}

void reportFailure(ViewState& state, Transport& transport, const std::exception& ex) {
    transport.close();
    state.waiting = false;
    state.playerId = 0;
    const std::string message = ex.what();
    state.error = sf::String::fromUtf8(message.begin(), message.end());
}

void activate(ViewState& state, Transport& transport, Screen target) {
    if (state.waiting) return;
    if (state.screen == Screen::Connect) {
        try {
            const auto body = makeHello(utf8(state.fields[Nickname]));
            auto endpoint = parseEndpoint(utf8(state.fields[Host]), utf8(state.fields[Port]));
            transport.open(endpoint);
            transport.send(body);
            state.waiting = true;
            state.error.clear();
        } catch (const std::exception& ex) {
            reportFailure(state, transport, ex);
        }
        return;
    }
    if (target == Screen::Connect) {
        transport.close();
        state.playerId = 0;
    }
    goTo(state, target);
}

void pollWelcome(ViewState& state, Transport& transport) {
    if (!state.waiting) return;
    try {
        if (const auto body = transport.poll()) {
            state.playerId = readWelcome(*body);
            state.waiting = false;
            goTo(state, Screen::Lobby);
        }
    } catch (const std::exception& ex) {
        reportFailure(state, transport, ex);
    }
}

void enterText(ViewState& state, const sf::String& input) {
    auto& field = state.fields[state.focus];
    for (auto ch : input) {
        if (ch < 32 || (ch >= 127 && ch < 160) || (ch >= 0xD800 && ch <= 0xDFFF) || ch > 0x10FFFF)
            continue;
        if (state.selectAll) {
            field.clear();
            state.selectAll = false;
        }
        if (field.getSize() < 254) field += ch;
        state.error.clear();
    }
}

void handleEvent(const sf::Event& event, sf::RenderWindow& window, ViewState& state, Transport& transport) {
    if (event.type == sf::Event::Closed) {
        window.close();
        return;
    }
    if (state.waiting) return;
    const int fieldCount = state.screen == Screen::Connect ? FieldCount : 0;
    const auto& actions = buttons(state.screen);
    const bool editing = state.focus < fieldCount;
    if (event.type == sf::Event::MouseButtonPressed && event.mouseButton.button == sf::Mouse::Left) {
        auto point = window.mapPixelToCoords({event.mouseButton.x, event.mouseButton.y});
        for (int i = 0; i < fieldCount; ++i) {
            if (fieldBounds[i].contains(point)) {
                state.focus = i;
                state.selectAll = false;
                return;
            }
        }
        for (const auto& action : actions) {
            if (action.bounds.contains(point)) {
                activate(state, transport, action.target);
                return;
            }
        }
    } else if (event.type == sf::Event::TextEntered && editing) {
        enterText(state, sf::String(event.text.unicode));
    } else if (event.type == sf::Event::KeyReleased && event.key.code == sf::Keyboard::Enter) {
        const auto target = editing ? Screen::Lobby : actions[state.focus - fieldCount].target;
        activate(state, transport, target);
    } else if (event.type == sf::Event::KeyPressed) {
        const auto key = event.key.code;
        if (key == sf::Keyboard::Tab) {
            const int count = fieldCount + static_cast<int>(actions.size());
            state.focus = (state.focus + (event.key.shift ? count - 1 : 1)) % count;
            state.selectAll = false;
        } else if (key == sf::Keyboard::Escape && state.screen != Screen::Connect) {
            activate(state, transport, state.screen == Screen::Lobby ? Screen::Connect : Screen::Lobby);
        } else if (editing && event.key.control && key == sf::Keyboard::A) {
            state.selectAll = true;
        } else if (editing && event.key.control && key == sf::Keyboard::V) {
            enterText(state, sf::Clipboard::getString());
        } else if (editing && key == sf::Keyboard::Backspace) {
            auto& field = state.fields[state.focus];
            if (state.selectAll) field.clear();
            else if (!field.isEmpty()) field.erase(field.getSize() - 1);
            state.selectAll = false;
            state.error.clear();
        }
    }
}

} // namespace

int main() {
    sf::Font font;
    if (!loadFont(font)) {
        std::cerr << "Could not load a system font for the client window.\n";
        return 1;
    }
    sf::RenderWindow window(sf::VideoMode(928, 608), "Paint the Floor", sf::Style::Titlebar | sf::Style::Close);
    window.setFramerateLimit(60);
    client::MockTransport transport;
    client::ViewState state;
    while (window.isOpen()) {
        sf::Event event{};
        while (window.pollEvent(event)) handleEvent(event, window, state, transport);
        if (!window.isOpen()) break;
        pollWelcome(state, transport);
        client::drawScreen(window, font, state);
    }
    transport.close();
}
