// FFCC port: levels change their season when the caravan returns to them in a later year.
//
// The scripts count, per level, how often its myrrh has grown back (incMana in every .cft): four cleared levels after
// it was taken, so in a later year, and only ever by finishing another level. The game makes the monsters stronger by
// the same count. From the first time on, the textures in texture_replacements/variants/<level> are used, if any.
//
// Facts used: CGame at 0x8021EEC0, m_gameWork at +8; m_bossArtifactStageTable at +0x28 of that and
// m_bossArtifactStageIndex at +0x13CC (FFCC-Decomp include/ffcc/game.h). Each level's script sets the index.
#include "runtime_log.h"
#include "memory.h"

#include <aurora/gfx.h>

#include <cstdint>
#include <iterator>

#if defined(RECOMP_PROJECT_FFCC)

namespace {
constexpr uint32_t kWork = 0x8021EEC0u + 8, kGrownBack = kWork + 0x28, kLevel = kWork + 0x13CC;
// In the order of the index; the names are those of scripts/ffcc/remaster_textures.py.
constexpr const char* kLevels[] = {"river-belle", "goblin-wall", "cathuriges", "mushroom-forest", "tida",
                                   "moschet-manor", "kilanda", "daemons-court", "selepation-cave", "veo-lu-sluice",
                                   "lynari-desert", "conall-curach", "rebena-te-ra", "mount-vellenge"};
} // namespace

namespace FfccSeasons {
void Tick() {
    static const char* shown = "";
    const uint32_t level = ::Memory::Read16(kLevel);
    const bool returned = level < std::size(kLevels) && int32_t(::Memory::Read32(kGrownBack + level * 4)) > 0;
    const char* const season = returned ? kLevels[level] : "";
    if (season == shown) return;
    shown = season;
    aurora_set_texture_replacement_variant(season);
    RT_LOG(RT_TAG_OS) << "season: " << (returned ? season : "none") << std::endl;
}
} // namespace FfccSeasons

#endif
