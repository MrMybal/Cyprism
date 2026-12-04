#pragma once

#include "CyprismeInsight.h"
#include <cstdint>
#if CYPRISME_TRACE_ENABLED
#include <CyInsightLib/CyInsight.hpp>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#endif

namespace cyprisme::tools {
// Application-only helper. Construct before measured scopes and worker-owning
// objects, so they all finish before Stop(). Never used inside library code.
class TraceSession {
public:
    explicit TraceSession(const char* threadName) noexcept {
#if CYPRISME_TRACE_ENABLED
        try {
            const std::string file = capturePath();
            if (!file.empty()) {
                cyi::Config config;
                config.file = file;
                config.max_threads = 256;
                config.events_per_thread = 1024;
                std::string error;
                session_ = std::make_unique<cyi::Session>();
                if (!session_->Start(config, error)) {
                    std::fprintf(stderr, "Cyprisme trace: %s\n", error.c_str());
                }
            }
            CYI_THREAD_NAME(threadName);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "Cyprisme trace: %s\n", error.what());
        } catch (...) {
            std::fprintf(stderr, "Cyprisme trace: could not start capture\n");
        }
#else
        (void)threadName;
#endif
    }
    ~TraceSession() noexcept {
#if CYPRISME_TRACE_ENABLED
        if (session_) session_->Stop();
#endif
    }
    TraceSession(const TraceSession&) = delete;
    TraceSession& operator=(const TraceSession&) = delete;
private:
#if CYPRISME_TRACE_ENABLED
    static std::string capturePath() {
#ifdef _MSC_VER
        char* value = nullptr;
        std::size_t length = 0;
        if (_dupenv_s(&value, &length, "CYPRISME_TRACE_FILE") != 0) return {};
        const std::unique_ptr<char, decltype(&std::free)> owned(value, &std::free);
        return value ? value : "";
#else
        const char* value = std::getenv("CYPRISME_TRACE_FILE");
        return value ? value : "";
#endif
    }
    std::unique_ptr<cyi::Session> session_;
#endif
};

class TraceFrame {
public:
    explicit TraceFrame(std::uint64_t frame) noexcept { CYI_FRAME_BEGIN(frame); (void)frame; }
    ~TraceFrame() noexcept { CYI_FRAME_END(); }
    TraceFrame(const TraceFrame&) = delete;
    TraceFrame& operator=(const TraceFrame&) = delete;
};
} // namespace cyprisme::tools
