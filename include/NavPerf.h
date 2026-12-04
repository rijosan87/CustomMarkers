#pragma once

#include <chrono>

namespace NavPerf {
    enum class Stage {
        Overlay,
        BuildFrame,
        Actors,
        Glance,
        Inspect,
        Count
    };

    bool Enabled();

    void BeginFrame();

    void AddCpu(Stage a_stage, double a_ms);
    void NoteViews(bool a_glance, bool a_inspect);

    void BeginSnapshotGpu();
    void EndSnapshot(double a_cpuMs);
    void BeginOverlayGpu();
    void EndOverlayGpu();

    void AddPart(const char* a_view, const char* a_part, double a_ms);

    void Count(const char* a_name, int a_value);

    class Laps {
    public:
        Laps(const char* a_view, const char* a_tail);
        ~Laps();
        void Mark(const char* a_part);
        Laps(const Laps&) = delete;
        Laps& operator=(const Laps&) = delete;

    private:
        const char* _view;
        const char* _tail;
        bool        _on;
        std::chrono::steady_clock::time_point _last{};
    };

    class CpuScope {
    public:
        explicit CpuScope(Stage a_stage) : _stage(a_stage), _on(Enabled()) {
            if (_on) _start = std::chrono::steady_clock::now();
        }
        ~CpuScope() {
            if (_on) AddCpu(_stage, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - _start).count());
        }
        CpuScope(const CpuScope&) = delete;
        CpuScope& operator=(const CpuScope&) = delete;

    private:
        Stage _stage;
        bool  _on;
        std::chrono::steady_clock::time_point _start{};
    };
}
