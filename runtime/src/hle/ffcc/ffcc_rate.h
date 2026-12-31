#pragma once
// How fast the game runs: the European version works out 25 game frames a second, the American and the Japanese 30. Each has its own
// numbers for everything it counts in frames, so neither is ever run at the other's speed.
#if FFCC_USA || FFCC_JAPAN
constexpr int kGameRate = 30;
#else
constexpr int kGameRate = 25;
#endif

// What players tell each other counts the teller's game frames. Those of a version with 30 a second begin at kThirty, so that
// everybody can play them back at the speed they were made; servers and older versions only see larger numbers.
constexpr long long kThirty = 1LL << 40;

// The scripts' own variables have the same numbers everywhere, but the Japanese scripts lack number 598.
#if FFCC_JAPAN
constexpr int ScriptNumber(int n) { return n > 598 ? n - 1 : n; }
#else
constexpr int ScriptNumber(int n) { return n; }
#endif

// Names: seven letters, in the Japanese version a few wide ones of two bytes each.
#if FFCC_JAPAN
constexpr unsigned kNameBytes = 16;
#else
constexpr unsigned kNameBytes = 7;
#endif

// What each version writes at the head of a save, and refuses to load otherwise (Mc::SaveDat: m_version, m_region, m_flags).
#if FFCC_JAPAN
constexpr char kSaveVersion[] = "0.19", kSaveRegion = 'J'; constexpr unsigned char kSaveFlags = 5;
#elif FFCC_USA
constexpr char kSaveVersion[] = "1.00", kSaveRegion = 'U'; constexpr unsigned char kSaveFlags = 0;
#else
constexpr char kSaveVersion[] = "1.00", kSaveRegion = 'E'; constexpr unsigned char kSaveFlags = 0;
#endif

// CMesMenu, a message window with its text (CMes): how much further on its parts lie in the European version. That one has two more
// numbers at 0x3D74; the Japanese has room for fewer letters and values, and no scale of its own for the height.
#if FFCC_JAPAN
constexpr unsigned kTextShift = 0x2004, kChoiceShift = 0x2014, kFrameShift = 0x201C, kWindowShift = 0x2024, kTextValues = 16;
#elif FFCC_USA
constexpr unsigned kTextShift = 0, kChoiceShift = 0, kFrameShift = 0, kWindowShift = 8, kTextValues = 20;
#else
constexpr unsigned kTextShift = 0, kChoiceShift = 0, kFrameShift = 0, kWindowShift = 0, kTextValues = 20;
#endif
