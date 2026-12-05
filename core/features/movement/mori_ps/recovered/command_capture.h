#pragma once
#include "private_model.h"
class CBaseUserCmdPB;

namespace mori::movement::pixelsurf::recovered
{
struct ButtonWords {std::uint64_t held{},changed{},scroll{};};
// BFF440's command capture, through botox's raw protobuf structs. Copies every
// supplied step, including unrelated buttons and per-step view changes.
// Failure leaves the output unchanged; no native command storage is modified.
bool capture_command(const CBaseUserCmdPB &,ButtonWords,CommandFrame &);
} // namespace mori::movement::pixelsurf::recovered
