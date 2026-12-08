#pragma once

#include <SFML/Graphics.hpp>
#include <array>
#include <vector>

namespace client {

enum class Screen { Connect, Lobby, Match, Result, Scores };
enum Field { Nickname, Host, Port, FieldCount };

struct ViewState {
    Screen screen = Screen::Connect;
    std::array<sf::String, FieldCount> fields = {L"", L"127.0.0.1", L"54000"};
    int focus = 0;
    bool selectAll = false;
    bool waiting = false;
    int playerId = 0;
    sf::String error;
};

struct Button {
    sf::FloatRect bounds;
    const wchar_t* label;
    Screen target;
};

extern const std::array<sf::FloatRect, FieldCount> fieldBounds;
const std::vector<Button>& buttons(Screen screen);
void drawScreen(sf::RenderWindow& window, const sf::Font& font, const ViewState& state);

} // namespace client
