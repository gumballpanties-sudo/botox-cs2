#pragma once
#include "../utils/utils.h"

namespace n_console
{
	enum class log_level {
		NORMAL,
		WARNING,
		ERROR_
	};

	struct impl_t {
		template< log_level level = log_level::NORMAL >
		void print( const char* text )
		{
			if constexpr ( level == log_level::NORMAL )
				MESSAGE_INFO( "%s", text )
			else if constexpr ( level == log_level::WARNING )
				MESSAGE( "%s", text )
			else
				MESSAGE_ERROR( "%s", text )
		}
	};
}

inline n_console::impl_t g_console{ };
