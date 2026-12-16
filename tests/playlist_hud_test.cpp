#include <iostream>
#include "../src/radio_hud.hpp"
#define REQUIRE(expr) do { if (!(expr)) { std::cerr << "FAIL " << __LINE__ << ": " << #expr << '\n'; return 1; } } while (0)
#include "playlist_hud_checks.inc"
int main() { return check_playlist_hud(); }
