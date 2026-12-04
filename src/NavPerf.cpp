
#include "NavPerf.h"
#include "Settings.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <format>
#include <array>
#include <string>
#include <vector>

#include <SKSE/SKSE.h>

namespace NavPerf {
    namespace {
        using Microsoft::WRL::ComPtr;
        using Clock = std::chrono::steady_clock;

        constexpr auto kReportEvery = std::chrono::seconds(5);

        struct Stat {
            double sum = 0.0;
            double worst = 0.0;
            int    count = 0;

            void Add(double a_ms) {
                sum += a_ms;
                worst = (std::max)(worst, a_ms);
                ++count;
            }
            double Avg() const { return count ? sum / count : 0.0; }
        };

        class GpuTimer {
        public:
            void Begin(ID3D11Device* a_device, ID3D11DeviceContext* a_context, Stat& a_out) {
                Collect(a_context, a_out);
                for (std::size_t i = 0; i < _slots.size(); ++i) {
                    auto& slot = _slots[i];
                    if (slot.pending) continue;
                    if (!slot.disjoint && !Create(a_device, slot)) return;
                    a_context->Begin(slot.disjoint.Get());
                    a_context->End(slot.start.Get());
                    _active = static_cast<int>(i);
                    return;
                }
            }

            void End(ID3D11DeviceContext* a_context) {
                if (_active < 0) return;
                auto& slot = _slots[static_cast<std::size_t>(_active)];
                a_context->End(slot.end.Get());
                a_context->End(slot.disjoint.Get());
                slot.pending = true;
                _active = -1;
            }

            void Collect(ID3D11DeviceContext* a_context, Stat& a_out) {
                constexpr UINT kNoFlush = D3D11_ASYNC_GETDATA_DONOTFLUSH;
                for (auto& slot : _slots) {
                    if (!slot.pending) continue;
                    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
                    UINT64 start = 0, end = 0;
                    if (a_context->GetData(slot.disjoint.Get(), &clock, sizeof(clock), kNoFlush) != S_OK ||
                        a_context->GetData(slot.start.Get(), &start, sizeof(start), kNoFlush) != S_OK ||
                        a_context->GetData(slot.end.Get(), &end, sizeof(end), kNoFlush) != S_OK)
                        continue;
                    slot.pending = false;
                    if (!clock.Disjoint && clock.Frequency != 0 && end >= start)
                        a_out.Add((end - start) * 1000.0 / clock.Frequency);
                }
            }

        private:
            struct Slot {
                ComPtr<ID3D11Query> disjoint, start, end;
                bool pending = false;
            };

            static bool Create(ID3D11Device* a_device, Slot& a_slot) {
                if (!a_device) return false;
                D3D11_QUERY_DESC desc{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
                if (FAILED(a_device->CreateQuery(&desc, a_slot.disjoint.GetAddressOf()))) return false;
                desc.Query = D3D11_QUERY_TIMESTAMP;
                if (FAILED(a_device->CreateQuery(&desc, a_slot.start.GetAddressOf())) ||
                    FAILED(a_device->CreateQuery(&desc, a_slot.end.GetAddressOf()))) {
                    a_slot.disjoint.Reset();
                    return false;
                }
                return true;
            }

            std::array<Slot, 4> _slots{};
            int _active = -1;
        };

        struct Window {
            Clock::time_point started{};
            Clock::time_point lastFrame{};
            Stat frameGap;
            std::array<Stat, static_cast<std::size_t>(Stage::Count)> cpu{};
            int  glanceFrames = 0;
            int  inspectFrames = 0;
            Stat snapshotCpu;
            Stat snapshotGpu;
            Stat overlayGpu;
        };

        Window   g_window;
        std::vector<std::pair<std::string, Stat>> g_parts;

        std::vector<std::pair<std::string, int>> g_counts;

        Stat& Part(const char* a_view, const char* a_part) {
            std::string key = std::string(a_view) + "." + a_part;
            for (auto& [name, stat] : g_parts)
                if (name == key) return stat;
            return g_parts.emplace_back(std::move(key), Stat{}).second;
        }
        GpuTimer g_snapshotTimer;
        GpuTimer g_overlayTimer;

        ID3D11Device* Device() {
            auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
            return renderer ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder) : nullptr;
        }

        ID3D11DeviceContext* Context() {
            auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
            return renderer ? reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context) : nullptr;
        }

        int Percent(int a_part, int a_whole) { return a_whole ? a_part * 100 / a_whole : 0; }

        void WriteParts() {
            if (g_parts.empty()) return;
            auto parts = g_parts;
            std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.second.Avg() > b.second.Avg(); });
            std::string line;
            for (const auto& [name, stat] : parts)
                line += std::format(" {}={:.2f}/{:.2f}", name, stat.Avg(), stat.worst);
            SKSE::log::info("MinimapPerf parts avg/worst ms:{}", line);
        }

        void WriteCounts() {
            if (g_counts.empty()) return;
            std::string line;
            for (const auto& [name, value] : g_counts)
                line += std::format(" {}={}", name, value);
            SKSE::log::info("MinimapPerf counts max:{}", line);
        }

        void WriteReport(double a_seconds) {
            const auto& w = g_window;
            const auto& s = *Settings::GetSingleton();
            const auto cpu = [&](Stage a_stage) -> const Stat& { return w.cpu[static_cast<std::size_t>(a_stage)]; };
            const int frames = w.frameGap.count;
            SKSE::log::info(
                "MinimapPerf: {:.1f}s fps={:.1f} frame avg={:.2f} worst={:.2f}ms | shown glance={}% inspect={}% | "
                "cpu avg/worst ms overlay={:.2f}/{:.2f} buildFrame={:.2f}/{:.2f} actors={:.2f}/{:.2f} glance={:.2f}/{:.2f} inspect={:.2f}/{:.2f} | "
                "snapshots={} cpu={:.2f}/{:.2f} gpu={:.2f}/{:.2f} | overlay gpu={:.2f}/{:.2f} | "
                "sharpFraming={} snapshotLog={}",
                a_seconds, frames / a_seconds, w.frameGap.Avg(), w.frameGap.worst,
                Percent(w.glanceFrames, frames), Percent(w.inspectFrames, frames),
                cpu(Stage::Overlay).Avg(), cpu(Stage::Overlay).worst,
                cpu(Stage::BuildFrame).Avg(), cpu(Stage::BuildFrame).worst,
                cpu(Stage::Actors).Avg(), cpu(Stage::Actors).worst,
                cpu(Stage::Glance).Avg(), cpu(Stage::Glance).worst,
                cpu(Stage::Inspect).Avg(), cpu(Stage::Inspect).worst,
                w.snapshotCpu.count, w.snapshotCpu.Avg(), w.snapshotCpu.worst,
                w.snapshotGpu.Avg(), w.snapshotGpu.worst,
                w.overlayGpu.Avg(), w.overlayGpu.worst,
                s.navLookSharpFraming, s.minimapSnapshotLog);
            WriteParts();
            WriteCounts();
        }
    }

    bool Enabled() {
        return Settings::GetSingleton()->minimapPerfLog;
    }

    void BeginFrame() {
        if (!Enabled()) {
            g_window = {};
            return;
        }
        const auto now = Clock::now();
        auto& w = g_window;
        if (w.started == Clock::time_point{}) {
            w.started = now;
            w.lastFrame = now;
            return;
        }
        w.frameGap.Add(std::chrono::duration<double, std::milli>(now - w.lastFrame).count());
        w.lastFrame = now;

        if (auto* context = Context()) {
            g_snapshotTimer.Collect(context, w.snapshotGpu);
            g_overlayTimer.Collect(context, w.overlayGpu);
        }

        const auto elapsed = now - w.started;
        if (elapsed < kReportEvery) return;
        WriteReport(std::chrono::duration<double>(elapsed).count());
        w = {};
        g_parts.clear();
        g_counts.clear();
        w.started = now;
        w.lastFrame = now;
    }

    void AddCpu(Stage a_stage, double a_ms) {
        if (!Enabled()) return;
        g_window.cpu[static_cast<std::size_t>(a_stage)].Add(a_ms);
    }

    void NoteViews(bool a_glance, bool a_inspect) {
        if (!Enabled()) return;
        if (a_glance) ++g_window.glanceFrames;
        if (a_inspect) ++g_window.inspectFrames;
    }

    void AddPart(const char* a_view, const char* a_part, double a_ms) {
        if (!Enabled()) return;
        Part(a_view, a_part).Add(a_ms);
    }

    void Count(const char* a_name, int a_value) {
        if (!Enabled()) return;
        for (auto& [name, value] : g_counts) {
            if (name == a_name) {
                value = (std::max)(value, a_value);
                return;
            }
        }
        g_counts.emplace_back(a_name, a_value);
    }

    Laps::Laps(const char* a_view, const char* a_tail) : _view(a_view), _tail(a_tail), _on(Enabled()) {
        if (_on) _last = Clock::now();
    }

    Laps::~Laps() {
        Mark(_tail);
    }

    void Laps::Mark(const char* a_part) {
        if (!_on) return;
        const auto now = Clock::now();
        Part(_view, a_part).Add(std::chrono::duration<double, std::milli>(now - _last).count());
        _last = now;
    }

    void BeginSnapshotGpu() {
        if (!Enabled()) return;
        if (auto* context = Context()) g_snapshotTimer.Begin(Device(), context, g_window.snapshotGpu);
    }

    void EndSnapshot(double a_cpuMs) {
        if (!Enabled()) return;
        if (auto* context = Context()) g_snapshotTimer.End(context);
        g_window.snapshotCpu.Add(a_cpuMs);
    }

    void BeginOverlayGpu() {
        if (!Enabled()) return;
        if (auto* context = Context()) g_overlayTimer.Begin(Device(), context, g_window.overlayGpu);
    }

    void EndOverlayGpu() {
        if (!Enabled()) return;
        if (auto* context = Context()) g_overlayTimer.End(context);
    }
}
