#pragma once

// IWYU pragma: private

// ok no namespace fl

/// @file is_ch32.h
/// @brief WCH (Nanjing Qinheng) CH32 RISC-V platform detection macros
///
/// The part-number inputs come from the board definition (fbuild) or the
/// vendor core; FastLED reads them and never defines them.
///
/// - FL_IS_WCH: any WCH part FastLED has a port for
/// - FL_IS_WCH_CH32V00X: CH32V003 series (OpenWCH `CH32V00X`)
/// - FL_IS_WCH_CH32V003: CH32V003 (RV32EC, 48 MHz, 16 KB flash, 2 KB SRAM)
///
/// CH32V002/V004/V005/V006/V007 are a different OpenWCH series (`CH32VM00X`,
/// other vendor headers and pin maps) and are deliberately not matched, nor are
/// the larger CH32V10x/20x/30x parts. They stop at the "platform isn't
/// recognized" error in led_sysdefs.h.

#if defined(CH32V003) || defined(CH32V003F4) || defined(CH32V003A4) || \
    defined(CH32V003J4)
#define FL_IS_WCH_CH32V003
#endif

#if defined(FL_IS_WCH_CH32V003)
#define FL_IS_WCH_CH32V00X
#endif

#if defined(FL_IS_WCH_CH32V00X)
#define FL_IS_WCH
#endif
