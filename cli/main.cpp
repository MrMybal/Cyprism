#include "TraceSession.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/Reader.h"

#if defined(CYPRISME_WITH_GLTF) && CYPRISME_WITH_GLTF
#include "cyprisme/io/GltfDebugExporter.h"
#include "cyprisme/io/GltfImporter.h"
#endif

#include <cyskalyr/core/Scalar.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

/// The arguments in UTF-8, as the library takes its file names. Windows gives those of main() in the code
/// page of the machine: a file with an accent was not found.
std::vector<std::string> utf8Arguments(int argc, char** argv) {
    std::vector<std::string> out;
#if defined(_WIN32)
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 0; i < count; ++i) {
            const int size = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string argument(size > 0 ? static_cast<std::size_t>(size) : 1u, '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, argument.data(), size, nullptr, nullptr);
            argument.pop_back(); // the final zero
            out.push_back(std::move(argument));
        }
        LocalFree(wide);
        return out;
    }
#endif
    out.assign(argv, argv + argc);
    return out;
}

void printUsage() {
    std::printf(
        "cyprisme_cli v%s — Cyprisme 3D Geometry Toolchain\n"
        "Usage:\n"
        "  cyprisme_cli cook <input.gltf|glb> <output.cyprisme> [options]\n"
        "      --max-verts <N>   Max vertices per meshlet (default: 64)\n"
        "      --max-tris <N>    Max triangles per meshlet (default: 64)\n"
        "      --quant <16|21|32> Position quantization bits (default: 16)\n"
        "      --dag             Build virtualized Cluster DAG\n"
        "      --proxies         Build Collision & Visibility proxies\n"
        "  cyprisme_cli inspect <file.cyprisme>\n"
        "  cyprisme_cli validate <file.cyprisme>\n"
        "  cyprisme_cli dump-debug <file.cyprisme> <output.obj|output.glb> [--mode meshlets|lod|collision|visibility]\n",
        cyprisme::versionString());
}

void hashColor(cyprisme::u32 id, float& r, float& g, float& b) noexcept {
    const cyprisme::u32 h = (id * 2654435761u) ^ (id >> 13u);
    r = 0.25f + 0.70f * static_cast<float>(h & 0xFFu) / 255.0f;
    g = 0.25f + 0.70f * static_cast<float>((h >> 8u) & 0xFFu) / 255.0f;
    b = 0.25f + 0.70f * static_cast<float>((h >> 16u) & 0xFFu) / 255.0f;
}

int cmdCook(int argc, char** argv) {
#if !(defined(CYPRISME_WITH_GLTF) && CYPRISME_WITH_GLTF)
    (void)argc;
    (void)argv;
    std::fprintf(stderr, "Error: cyprisme_cli was built without CYPRISME_BUILD_GLTF.\n");
    return 1;
#else
    if (argc < 4) {
        printUsage();
        return 1;
    }
    const std::string_view inputPath = argv[2];
    const std::string_view outputPath = argv[3];

    cyprisme::CookSettings settings{};
    for (int i = 4; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--max-verts" && i + 1 < argc) {
            settings.meshlet.maxVertices = static_cast<cyprisme::u32>(std::strtoul(argv[++i], nullptr, 10));
        } else if (arg == "--max-tris" && i + 1 < argc) {
            settings.meshlet.maxTriangles = static_cast<cyprisme::u32>(std::strtoul(argv[++i], nullptr, 10));
        } else if (arg == "--quant" && i + 1 < argc) {
            const int bits = std::atoi(argv[++i]);
            if (bits == 32) settings.positionQuantization = cyprisme::PositionQuantizationMode::Float32;
            else if (bits == 21) settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm21;
            else settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm16;
        } else if (arg == "--dag") {
            settings.buildClusterDag = true;
        } else if (arg == "--proxies") {
            settings.buildCollisionProxy = true;
            settings.buildVisibilityProxy = true;
        }
    }

    auto gltfRes = cyprisme::importGltfFromFile(inputPath);
    if (!gltfRes) {
        std::fprintf(stderr, "Import error (%s): %s\n",
                     cyprisme::statusCodeName(gltfRes.code()), gltfRes.status().message.c_str());
        return 1;
    }

    auto cookRes = cyprisme::cookMesh(gltfRes.value().mergedMesh, settings);
    if (!cookRes) {
        std::fprintf(stderr, "Cook error (%s): %s\n",
                     cyprisme::statusCodeName(cookRes.code()), cookRes.status().message.c_str());
        return 1;
    }

    const auto status = cyprisme::writeCyprismeToFile(cookRes.value().asset, outputPath);
    if (!status) {
        std::fprintf(stderr, "Write error (%s): %s\n",
                     cyprisme::statusCodeName(status.code), status.message.c_str());
        return 1;
    }

    std::printf("Cooked '%.*s' -> '%.*s' (meshlets=%llu, triangles=%llu, pages=%zu)\n",
                static_cast<int>(inputPath.size()), inputPath.data(),
                static_cast<int>(outputPath.size()), outputPath.data(),
                static_cast<unsigned long long>(cookRes.value().asset.totalResidentMeshlets()),
                static_cast<unsigned long long>(cookRes.value().asset.totalResidentTriangles()),
                cookRes.value().asset.pages.size());
    return 0;
#endif
}

int cmdInspect(int argc, char** argv) {
    if (argc < 3) {
        printUsage();
        return 1;
    }
    auto res = cyprisme::readCyprismeFromFile(argv[2]);
    if (!res) {
        std::fprintf(stderr, "Read error (%s): %s\n",
                     cyprisme::statusCodeName(res.code()), res.status().message.c_str());
        return 1;
    }
    const auto& a = res.value();
    std::printf("Cyprisme Asset: %s\n", argv[2]);
    std::printf("  Format Version : %u.%u\n", a.formatMajor, a.formatMinor);
    std::printf("  Content Hash64 : 0x%016llx\n", static_cast<unsigned long long>(a.contentHash64));
    std::printf("  Local AABB     : min(%.3f, %.3f, %.3f) max(%.3f, %.3f, %.3f)\n",
                a.localAabb.lower.x, a.localAabb.lower.y, a.localAabb.lower.z,
                a.localAabb.upper.x, a.localAabb.upper.y, a.localAabb.upper.z);
    std::printf("  cyskalyr::Sphere : center(%.3f, %.3f, %.3f) r=%.3f\n",
                a.boundingSphere.center.x, a.boundingSphere.center.y, a.boundingSphere.center.z,
                a.boundingSphere.radius);
    std::printf("  Materials      : %zu\n", a.materials.size());
    for (std::size_t i = 0; i < a.materials.size(); ++i) {
        std::printf("    [%zu] '%s' flags=0x%08x alphaCutoff=%.2f\n", i,
                    a.materials[i].name.c_str(),
                    static_cast<unsigned>(a.materials[i].flags), a.materials[i].alphaCutoff);
    }
    std::printf("  Submeshes      : %zu\n", a.submeshes.size());
    std::printf("  Pages          : %zu (meshlets=%llu, triangles=%llu)\n",
                a.pageTable.size(),
                static_cast<unsigned long long>(a.totalResidentMeshlets()),
                static_cast<unsigned long long>(a.totalResidentTriangles()));
    std::printf("  DAG Groups/Nodes: %zu / %zu (maxLod=%u)\n",
                a.dagGroups.size(), a.dagNodes.size(), a.maxLodLevel);
    std::printf("  Proxies        : collision=%zu tris, visibility=%zu tris\n",
                a.collisionProxy.indices.size() / 3u, a.visibilityProxy.indices.size() / 3u);
    std::printf("  UserChunks     : %zu\n", a.userChunks.size());
    return 0;
}

int cmdValidate(int argc, char** argv) {
    if (argc < 3) {
        printUsage();
        return 1;
    }
    cyprisme::ReadOptions opts{};
    opts.verifyContentHash = true;
    opts.loadAllPages = true;
    auto res = cyprisme::readCyprismeFromFile(argv[2], opts);
    if (!res) {
        std::fprintf(stderr, "INVALID (%s): %s\n",
                     cyprisme::statusCodeName(res.code()), res.status().message.c_str());
        return 1;
    }
    const auto& asset = res.value();
    for (const auto& page : asset.pages) {
        for (const auto& m : page.meshlets) {
            if (m.vertexOffset + m.vertexCount > page.meshletVertices.size() ||
                m.triangleOffset + m.triangleCount * 3u > page.meshletTriangles.size()) {
                std::fprintf(stderr, "INVALID: Meshlet slice out of bounds in page %u\n",
                             page.pageIndex);
                return 1;
            }
            for (cyprisme::u32 t = 0; t < m.triangleCount * 3u; ++t) {
                const cyprisme::u8 lv = page.meshletTriangles[m.triangleOffset + t];
                if (lv >= m.vertexCount) {
                    std::fprintf(stderr, "INVALID: Local triangle index out of bounds\n");
                    return 1;
                }
                const cyprisme::u32 pv = page.meshletVertices[m.vertexOffset + lv];
                if (pv >= page.vertexCount) {
                    std::fprintf(stderr, "INVALID: Page vertex ref out of bounds\n");
                    return 1;
                }
                const auto p = asset.decodePosition(page, pv);
                if (!cyskalyr::isFinite(p.x) || !cyskalyr::isFinite(p.y) || !cyskalyr::isFinite(p.z)) {
                    std::fprintf(stderr, "INVALID: Non-finite vertex position\n");
                    return 1;
                }
            }
        }
    }
    std::printf("VALID: %s (hash=0x%016llx, pages=%zu, meshlets=%llu)\n", argv[2],
                static_cast<unsigned long long>(asset.contentHash64), asset.pages.size(),
                static_cast<unsigned long long>(asset.totalResidentMeshlets()));
    return 0;
}

int cmdDumpDebug(int argc, char** argv) {
    if (argc < 4) {
        printUsage();
        return 1;
    }
    std::string mode = "meshlets";
    for (int i = 4; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--mode" && i + 1 < argc) {
            mode = argv[++i];
        }
    }

    auto res = cyprisme::readCyprismeFromFile(argv[2]);
    if (!res) {
        std::fprintf(stderr, "Read error (%s): %s\n",
                     cyprisme::statusCodeName(res.code()), res.status().message.c_str());
        return 1;
    }
    const auto& asset = res.value();

    const std::string_view outPath = argv[3];
    const bool wantsGlb =
        outPath.size() >= 4 &&
        (outPath.substr(outPath.size() - 4) == ".glb" ||
         outPath.substr(outPath.size() - 4) == ".GLB");

    if (wantsGlb) {
#if defined(CYPRISME_WITH_GLTF) && CYPRISME_WITH_GLTF
        cyprisme::DebugGlbExportOptions glbOpts{};
        if (mode == "lod") glbOpts.mode = cyprisme::DebugColorMode::LodLevel;
        else if (mode == "collision") glbOpts.mode = cyprisme::DebugColorMode::CollisionProxy;
        else if (mode == "visibility") glbOpts.mode = cyprisme::DebugColorMode::VisibilityProxy;
        else glbOpts.mode = cyprisme::DebugColorMode::Meshlets;

        const auto st = cyprisme::exportDebugGlbToFile(asset, outPath, glbOpts);
        if (!st) {
            std::fprintf(stderr, "GLB export error (%s): %s\n",
                         cyprisme::statusCodeName(st.code), st.message.c_str());
            return 1;
        }
        std::printf("Exported debug GLB (mode=%s) to %s\n", mode.c_str(), argv[3]);
        return 0;
#else
        std::fprintf(stderr, "Error: GLB export requires CYPRISME_BUILD_GLTF=ON.\n");
        return 1;
#endif
    }

    std::ofstream out(std::filesystem::path(reinterpret_cast<const char8_t*>(argv[3])), std::ios::trunc);
    if (!out) {
        std::fprintf(stderr, "Failed to open output OBJ '%s'\n", argv[3]);
        return 1;
    }

    out << "# Cyprisme debug dump (mode=" << mode << ")\n";
    cyprisme::u32 objVertOffset = 1u;

    if ((mode == "collision" && !asset.collisionProxy.empty()) ||
        (mode == "visibility" && !asset.visibilityProxy.empty())) {
        const auto& proxy = (mode == "collision") ? asset.collisionProxy : asset.visibilityProxy;
        float cr = 0.2f, cg = 0.8f, cb = 0.3f;
        if (mode == "visibility") {
            cr = 0.2f;
            cg = 0.5f;
            cb = 0.95f;
        }
        out << "g " << mode << "_proxy\n";
        for (const auto& p : proxy.positions) {
            out << "v " << p.x << " " << p.y << " " << p.z << " " << cr << " " << cg << " " << cb
                << "\n";
        }
        for (std::size_t i = 0; i + 2 < proxy.indices.size(); i += 3u) {
            out << "f " << (proxy.indices[i] + 1u) << " " << (proxy.indices[i + 1u] + 1u) << " "
                << (proxy.indices[i + 2u] + 1u) << "\n";
        }
        out.close();
        if (!out) {
            std::fprintf(stderr, "Failed to write output OBJ '%s'\n", argv[3]);
            return 1;
        }
        std::printf("Dumped %s proxy (%zu tris) to %s\n", mode.c_str(),
                    proxy.indices.size() / 3u, argv[3]);
        return 0;
    }

    cyprisme::u32 globalMeshletId = 0u;
    for (const auto& page : asset.pages) {
        for (const auto& m : page.meshlets) {
            const cyprisme::u32 colorKey =
                (mode == "lod") ? page.lodMin : globalMeshletId;
            float r = 1.0f, g = 1.0f, b = 1.0f;
            hashColor(colorKey + 1u, r, g, b);
            out << "g meshlet_" << globalMeshletId << "_page_" << page.pageIndex << "\n";
            for (cyprisme::u32 v = 0; v < m.vertexCount; ++v) {
                const cyprisme::u32 pv = page.meshletVertices[m.vertexOffset + v];
                const auto p = asset.decodePosition(page, pv);
                out << "v " << p.x << " " << p.y << " " << p.z << " " << r << " " << g << " " << b
                    << "\n";
            }
            for (cyprisme::u32 t = 0; t < m.triangleCount; ++t) {
                const cyprisme::u32 i0 =
                    objVertOffset + page.meshletTriangles[m.triangleOffset + t * 3u + 0u];
                const cyprisme::u32 i1 =
                    objVertOffset + page.meshletTriangles[m.triangleOffset + t * 3u + 1u];
                const cyprisme::u32 i2 =
                    objVertOffset + page.meshletTriangles[m.triangleOffset + t * 3u + 2u];
                out << "f " << i0 << " " << i1 << " " << i2 << "\n";
            }
            objVertOffset += m.vertexCount;
            ++globalMeshletId;
        }
    }

    out.close();
    if (!out) {
        std::fprintf(stderr, "Failed to write output OBJ '%s'\n", argv[3]);
        return 1;
    }
    std::printf("Dumped %u meshlets to %s\n", globalMeshletId, argv[3]);
    return 0;
}

} // namespace

int main(int systemArgc, char** systemArgv) {
    std::vector<std::string> arguments = utf8Arguments(systemArgc, systemArgv);
    std::vector<char*> pointers;
    for (std::string& argument : arguments) {
        pointers.push_back(argument.data());
    }
    const int argc = static_cast<int>(pointers.size());
    char** const argv = pointers.data();
    cyprisme::tools::TraceSession traceSession("Cyprisme.CLI");
    cyprisme::tools::TraceFrame traceFrame(0);
    CYI_SCOPE("Cyprisme.CLI");
    if (argc < 2) {
        printUsage();
        return 1;
    }
    const std::string_view cmd = argv[1];
    if (cmd == "cook") {
        return cmdCook(argc, argv);
    }
    if (cmd == "inspect") {
        return cmdInspect(argc, argv);
    }
    if (cmd == "validate") {
        return cmdValidate(argc, argv);
    }
    if (cmd == "dump-debug") {
        return cmdDumpDebug(argc, argv);
    }
    printUsage();
    return 1;
}
