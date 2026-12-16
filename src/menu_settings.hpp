#pragma once
#include <windows.h>
#include <filesystem>
#include <map>
#include <string>
#include <vector>
namespace fm::menu {
enum class Tier { regular, advanced, ini };

// Shared by the menu, the profile reader and the wheel input handlers.
inline constexpr int max_seek_step_seconds = 20;
inline constexpr int max_wheel_volume_step = 10;

struct Field {
    std::string key, label, group, def, kind, choices;
    double low, high;
    bool restart;
    Tier tier = Tier::regular;
    std::string description, note{};
};
const std::vector<Field> &fields();
const Field *field(const std::string &);
std::string key_name(int vk);
int key_code(const std::string &uppercase_token);
bool valid(const Field &, const std::string &);
std::string upper(std::string);
std::map<std::string, std::string> values(const std::string &);
std::string edited(const std::string &, const std::string &, const std::string &);
std::string link_url(const std::string &);
// Empty for unsupported URL shapes. Identities never replace what is stored in youtube.txt.
std::string youtube_identity(const std::string &url);
std::string without_link(const std::string &, const std::string &);
bool read_file(const std::filesystem::path &, std::string &);
bool replace_file(const std::filesystem::path &, const std::string &expected, const std::string &desired,
                  std::string &error);

// controls_preset= in radio.ini. A preset is a complete binding set: it assigns every key in
// binding_keys() (an empty value leaves that action unassigned), so the individual key_* / pad_*
// lines are ignored while it is selected. "custom" (the default) uses those lines instead.
// The controller presets are built for the game's "hold D-pad Left" radio wheel: the left thumb
// stays on D-pad Left, the bumpers change stations and A / Cross turns the radio off, so wheel
// actions use Menu / View and Y / B / X under the right thumb (R3 only for the held play / pause),
// never the D-pad, bumpers or left stick.
struct ControlsPreset {
    std::string name;
    std::vector<std::pair<std::string, std::string>> bindings;
};
// The key_* / pad_* binding fields a preset sets, in catalog order: all of them except shuffle,
// Custom on/off and the anytime controller repeat, which keep their own lines under every preset.
const std::vector<std::string> &binding_keys();
bool preset_binding(const std::string &key);
const std::vector<ControlsPreset> &controls_presets();
// nullptr for custom, empty or unknown values (case-insensitive): the individual lines apply.
const ControlsPreset *controls_preset(const std::string &value);
// The menu's view of radio.ini: binding values replaced with the selected preset's.
void apply_controls_preset(std::map<std::string, std::string> &values);
} // namespace fm::menu
