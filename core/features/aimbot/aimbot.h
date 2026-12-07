#pragma once

#include "../features.h"

namespace f_aimbot { BOTOX_FEATURE_MODULE_API }

// velocity nospread ( rage find_spread_correction ): after every module's create move, before Prediction::Run
namespace n_nospread { void solve( CUserCmd* cmd ); }
