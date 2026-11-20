#include "HIKARI/Project/RuntimeFeatureRegistration.h"
#include "Scene/Features/HIKARI_RuntimeFeatureCatalog.h"

namespace HIKARI {

bool RegisterModuleOwnedRuntimeFeature(RuntimeFeatureCatalog& catalog, IRuntimeFeature* feature,
                                       RuntimeFeatureDestroyFn destroy) {
    return catalog.AddModuleOwned(feature, destroy);
}

} // namespace HIKARI
