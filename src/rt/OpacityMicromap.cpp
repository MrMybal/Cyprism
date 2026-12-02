#include "detail/Trace.h"
#include "cyprisme/rt/OpacityMicromap.h"

namespace cyprisme {

Result<OmmBuildDesc> buildOmmBuildDesc(const CyprismeAsset& asset) {
    CYI_SCOPE("Cyprisme.Runtime.OmmDesc");
    if (asset.ommData.empty()) {
        return Result<OmmBuildDesc>::error(StatusCode::NotFound,
                                           "Asset contains no Opacity Micromap data");
    }

    OmmBuildDesc desc{};
    desc.stateMode = asset.ommData.stateMode;
    desc.totalEntries = static_cast<u32>(asset.ommData.entries.size());
    desc.totalTriangles = static_cast<u32>(asset.ommData.triangleOmmIndices.size());
    desc.micromapArrayData = asset.ommData.micromapArray.data();
    desc.micromapArraySize = asset.ommData.micromapArray.size();
    desc.entries = asset.ommData.entries;
    desc.triangleOmmIndices = asset.ommData.triangleOmmIndices;
    desc.submeshes = asset.ommData.submeshes;

    for (i32 idx : desc.triangleOmmIndices) {
        if (idx == static_cast<i32>(OmmSpecialIndex::Opaque)) {
            ++desc.specialOpaqueTriangles;
        } else if (idx == static_cast<i32>(OmmSpecialIndex::Transparent)) {
            ++desc.specialTransparentTriangles;
        }
    }

    return desc;
}

} // namespace cyprisme
