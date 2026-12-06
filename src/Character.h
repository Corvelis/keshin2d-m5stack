#pragma once

#include <cstdint>

namespace keshin2d {

enum class Character : uint8_t { Chiwa, Airogu, Kurage, Count };
inline constexpr unsigned kCharacterCount = static_cast<unsigned>(Character::Count);

}  // namespace keshin2d
