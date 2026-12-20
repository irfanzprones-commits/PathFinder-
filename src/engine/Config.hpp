// Typed access to the mod settings (see mod.json) and the translation from settings to the
// core's option structs.
#pragma once

#include <Geode/Geode.hpp>

#include "../core/Generator.hpp"

#include <cstdint>
#include <string>

namespace apf::cfg {

inline bool flag(char const* key) {
    return geode::Mod::get()->getSettingValue<bool>(key);
}
inline int64_t integer(char const* key) {
    return geode::Mod::get()->getSettingValue<int64_t>(key);
}
inline std::string text(char const* key) {
    return geode::Mod::get()->getSettingValue<std::string>(key);
}

enum class Preset { Quick, Balanced, Thorough };

Preset preset();
char const* presetName(Preset p);
void setPreset(Preset p);
Preset nextPreset(Preset p);

// Generator options from the settings.  `startFrame` is where the search takes over from the
// clicks that are already in the macro.
pf::GenOptions genOptions(bool platformer, bool twoPlayer, uint32_t startFrame, bool verifyOnly);

}  // namespace apf::cfg
