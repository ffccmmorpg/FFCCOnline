#include "runtime_product.h"

namespace RuntimeProduct {

const Descriptor& Active() noexcept {
    static constexpr Descriptor descriptor{
        Kind::BaseGame,
#if defined(RECOMP_PROJECT_FFCC)
        "Crystal Chronicles Online",
#else
        "WiiCompiled",
#endif
    };
    return descriptor;
}

} // namespace RuntimeProduct
