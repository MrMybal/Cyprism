#pragma once

#include <CyInsightLib/Macros.hpp>

// Metadata is static and belongs to Cyprisme. Libraries only emit events;
// the executable owns the CyInsightLib session and capture destination.
namespace cyprisme::trace {
CYI_VALUE_DEFINE(inputTriangles, "Cyprisme.Cook.InputTriangles", "triangles", UInt64);
CYI_VALUE_DEFINE(outputMeshlets, "Cyprisme.Cook.OutputMeshlets", "meshlets", UInt64);
CYI_VALUE_DEFINE(outputPages, "Cyprisme.Cook.OutputPages", "pages", UInt64);
CYI_VALUE_DEFINE(batchSize, "Cyprisme.Cook.BatchSize", "assets", UInt64);
CYI_VALUE_DEFINE(residentBytes, "Cyprisme.Streaming.ResidentBytes", "bytes", UInt64);
CYI_VALUE_DEFINE(requestedPages, "Cyprisme.Streaming.RequestedPages", "pages", UInt64);
CYI_COUNTER_DEFINE(pageLoads, "Cyprisme.Streaming.PageLoads", "pages");
CYI_COUNTER_DEFINE(pageFailures, "Cyprisme.Streaming.PageFailures", "pages");
} // namespace cyprisme::trace
