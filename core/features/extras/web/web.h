#pragma once
#include <cstdint>

/* wndproc thread, menu closed: true = message eaten ( wheel / arrows over the placed screen ) */
bool Web_OnInput( unsigned msg, std::uintptr_t wparam );
