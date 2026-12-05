#pragma once
#include <cstdint>

namespace n_esp
{
	struct weapon_info_t {
		const char* m_name;
		const char* m_icon;
		int m_max_clip;
		bool m_is_gun;
	};

	inline weapon_info_t get_weapon_info( const std::uint16_t def_idx )
	{
		switch ( def_idx ) {
		case 1:  return { "desert eagle", reinterpret_cast< const char* >( u8"\uE001" ), 7, true };
		case 2:  return { "dual berettas", reinterpret_cast< const char* >( u8"\uE002" ), 30, true };
		case 3:  return { "five-seven", reinterpret_cast< const char* >( u8"\uE003" ), 20, true };
		case 4:  return { "glock-18", reinterpret_cast< const char* >( u8"\uE004" ), 20, true };
		case 7:  return { "ak-47", reinterpret_cast< const char* >( u8"\uE007" ), 30, true };
		case 8:  return { "aug", reinterpret_cast< const char* >( u8"\uE008" ), 30, true };
		case 9:  return { "awp", reinterpret_cast< const char* >( u8"\uE009" ), 5, true };
		case 10: return { "famas", reinterpret_cast< const char* >( u8"\uE00A" ), 25, true };
		case 11: return { "g3sg1", reinterpret_cast< const char* >( u8"\uE00B" ), 20, true };
		case 13: return { "galil ar", reinterpret_cast< const char* >( u8"\uE00D" ), 35, true };
		case 14: return { "m249", reinterpret_cast< const char* >( u8"\uE00E" ), 100, true };
		case 16: return { "m4a4", reinterpret_cast< const char* >( u8"\uE010" ), 30, true };
		case 17: return { "mac-10", reinterpret_cast< const char* >( u8"\uE011" ), 30, true };
		case 19: return { "p90", reinterpret_cast< const char* >( u8"\uE013" ), 50, true };
		case 23: return { "mp5-sd", reinterpret_cast< const char* >( u8"\uE017" ), 30, true };
		case 24: return { "ump-45", reinterpret_cast< const char* >( u8"\uE018" ), 25, true };
		case 25: return { "xm1014", reinterpret_cast< const char* >( u8"\uE019" ), 7, true };
		case 26: return { "pp-bizon", reinterpret_cast< const char* >( u8"\uE01A" ), 64, true };
		case 27: return { "mag-7", reinterpret_cast< const char* >( u8"\uE01B" ), 5, true };
		case 28: return { "negev", reinterpret_cast< const char* >( u8"\uE01C" ), 150, true };
		case 29: return { "sawed-off", reinterpret_cast< const char* >( u8"\uE01D" ), 7, true };
		case 30: return { "tec-9", reinterpret_cast< const char* >( u8"\uE01E" ), 18, true };
		case 31: return { "zeus x27", reinterpret_cast< const char* >( u8"\uE01F" ), 1, false };
		case 32: return { "p2000", reinterpret_cast< const char* >( u8"\uE020" ), 13, true };
		case 33: return { "mp7", reinterpret_cast< const char* >( u8"\uE021" ), 30, true };
		case 34: return { "mp9", reinterpret_cast< const char* >( u8"\uE022" ), 30, true };
		case 35: return { "nova", reinterpret_cast< const char* >( u8"\uE023" ), 8, true };
		case 36: return { "p250", reinterpret_cast< const char* >( u8"\uE024" ), 13, true };
		case 38: return { "scar-20", reinterpret_cast< const char* >( u8"\uE026" ), 20, true };
		case 39: return { "sg 553", reinterpret_cast< const char* >( u8"\uE027" ), 30, true };
		case 40: return { "ssg 08", reinterpret_cast< const char* >( u8"\uE028" ), 10, true };
		case 41: return { "knife", reinterpret_cast< const char* >( u8"\uE02A" ), 0, false };
		case 42: return { "knife", reinterpret_cast< const char* >( u8"\uE02A" ), 0, false };
		case 43: return { "flashbang", reinterpret_cast< const char* >( u8"\uE02B" ), 0, false };
		case 44: return { "he grenade", reinterpret_cast< const char* >( u8"\uE02C" ), 0, false };
		case 45: return { "smoke grenade", reinterpret_cast< const char* >( u8"\uE02D" ), 0, false };
		case 46: return { "molotov", reinterpret_cast< const char* >( u8"\uE02E" ), 0, false };
		case 47: return { "decoy", reinterpret_cast< const char* >( u8"\uE02F" ), 0, false };
		case 48: return { "incendiary", reinterpret_cast< const char* >( u8"\uE030" ), 0, false };
		case 49: return { "c4", reinterpret_cast< const char* >( u8"\uE031" ), 0, false };
		case 57: return { "medi-shot", reinterpret_cast< const char* >( u8"\uE039" ), 0, false };
		case 59: return { "knife", reinterpret_cast< const char* >( u8"\uE03B" ), 0, false };
		case 60: return { "m4a1-s", reinterpret_cast< const char* >( u8"\uE03C" ), 20, true };
		case 61: return { "usp-s", reinterpret_cast< const char* >( u8"\uE03D" ), 12, true };
		case 63: return { "cz75-auto", reinterpret_cast< const char* >( u8"\uE03F" ), 12, true };
		case 64: return { "r8 revolver", reinterpret_cast< const char* >( u8"\uE040" ), 8, true };
		case 500: return { "bayonet", reinterpret_cast< const char* >( u8"\uE1F4" ), 0, false };
		case 503: return { "classic knife", reinterpret_cast< const char* >( u8"\uE1F7" ), 0, false };
		case 505: return { "flip knife", reinterpret_cast< const char* >( u8"\uE1F9" ), 0, false };
		case 506: return { "gut knife", reinterpret_cast< const char* >( u8"\uE1FA" ), 0, false };
		case 507: return { "karambit", reinterpret_cast< const char* >( u8"\uE1FB" ), 0, false };
		case 508: return { "m9 bayonet", reinterpret_cast< const char* >( u8"\uE1FC" ), 0, false };
		case 509: return { "huntsman knife", reinterpret_cast< const char* >( u8"\uE1FD" ), 0, false };
		case 512: return { "falchion knife", reinterpret_cast< const char* >( u8"\uE200" ), 0, false };
		case 514: return { "bowie knife", reinterpret_cast< const char* >( u8"\uE202" ), 0, false };
		case 515: return { "butterfly knife", reinterpret_cast< const char* >( u8"\uE203" ), 0, false };
		case 516: return { "shadow daggers", reinterpret_cast< const char* >( u8"\uE204" ), 0, false };
		case 517: return { "paracord knife", reinterpret_cast< const char* >( u8"\uE205" ), 0, false };
		case 518: return { "survival knife", reinterpret_cast< const char* >( u8"\uE206" ), 0, false };
		case 519: return { "ursus knife", reinterpret_cast< const char* >( u8"\uE207" ), 0, false };
		case 520: return { "navaja knife", reinterpret_cast< const char* >( u8"\uE208" ), 0, false };
		case 521: return { "nomad knife", reinterpret_cast< const char* >( u8"\uE209" ), 0, false };
		case 522: return { "stiletto knife", reinterpret_cast< const char* >( u8"\uE20A" ), 0, false };
		case 523: return { "talon knife", reinterpret_cast< const char* >( u8"\uE20B" ), 0, false };
		case 525: return { "skeleton knife", reinterpret_cast< const char* >( u8"\uE20D" ), 0, false };
		case 526: return { "kukri knife", reinterpret_cast< const char* >( u8"\uE02A" ), 0, false };
		default: return { "unknown", "", 0, false };
		}
	}
}
