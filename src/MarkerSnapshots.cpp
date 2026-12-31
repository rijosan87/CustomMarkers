#include "MarkerSnapshots.h"
#include "CompassHook.h"
#include "InputHandler.h"
#include "LocalizationManager.h"
#include "MenuUtils.h"
#include "NavPerf.h"
#include "RimMarkerSource.h"
#include "Settings.h"
#include "SettingsMenu.h"

#include <DirectXTex.h>
#include <Windows.h>
#include <ShlObj.h>
#include <imgui.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <thread>
#include <unordered_map>

namespace MarkerSnapshots {
    namespace {
        using Clock = std::chrono::steady_clock;

        constexpr const wchar_t*   kOldFolder       = L"Data\\Interface\\CustomMarkers\\Images\\Auto";
        constexpr std::string_view kDocumentsPrefix = "Documents\\";
        constexpr const char*    kDraftSuffix = "_draft";

        constexpr auto        kPickInterval  = std::chrono::milliseconds(500);
        constexpr auto        kRequestMaxAge = std::chrono::milliseconds(250);
        constexpr std::size_t kWidthPx       = 960;
        constexpr std::size_t kHeightPx      = 540;
        constexpr float       kJpegQuality   = 0.88f;
        constexpr std::size_t kMaxCached     = 16;

        constexpr float kAimHeight      = 300.0f;
        constexpr float kCityAimHeight  = 1200.0f;
        constexpr float kCropShare      = 0.85f;
        constexpr float kSubjectX       = 0.50f;
        constexpr float kSubjectY       = 0.38f;
        constexpr float kSteadyShare    = 0.10f;
        constexpr auto  kSteadyMaxAge   = std::chrono::milliseconds(1250);
        constexpr float kSightShare     = 0.60f;
        constexpr int   kMaxSightChecks = 3;

        struct ShotWindow {
            float minDistance, maxDistance;
            float left, right, top, bottom;
        };
        constexpr ShotWindow kAutoWindow{ 500.0f, 6000.0f, 0.25f, 0.75f, 0.15f, 0.65f };
        constexpr ShotWindow kCityWindow{ 2500.0f, 9000.0f, 0.25f, 0.75f, 0.15f, 0.65f };
        constexpr ShotWindow kKeyWindow{ 200.0f, 10000.0f, 0.05f, 0.95f, 0.05f, 0.95f };

        constexpr float      kTooFarHintDistance = 30000.0f;
        constexpr ShotWindow kTooFarWindow{ kKeyWindow.maxDistance, kTooFarHintDistance, 0.05f, 0.95f, 0.05f, 0.95f };

        constexpr float kStandingAtDistance = 3000.0f;

        constexpr ShotWindow kFarUndiscoveredWindow{ kStandingAtDistance, kKeyWindow.maxDistance, 0.25f, 0.75f, 0.05f, 0.95f };

        enum class Grade { kNone, kDraft, kGood };

        struct Request {
            std::string       key;
            std::string       name;
            D3D11_BOX         box{};
            Grade             grade  = Grade::kNone;
            bool              manual = false;
            Clock::time_point made{};
        };

        struct Finished {
            std::string           key;
            DirectX::ScratchImage image;
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
            bool                  fromDisk = false;
        };

        struct Cached {
            ID3D11ShaderResourceView* srv      = nullptr;
            std::uint64_t             lastUsed = 0;
        };

        struct Place {
            RE::FormID   formID = 0;
            RE::NiPoint3 position;
        };

        bool                       s_hooked = false;
        std::atomic_bool           s_formatRefused{ false };
        std::atomic_bool           s_saveFailed{ false };
        std::atomic_bool           s_shotBusy{ false };
        std::atomic_bool           s_pickQueued{ false };
        std::atomic_bool           s_newGame{ true };
        std::atomic_bool           s_pictureAsked{ false };
        std::atomic_bool           s_indexReady{ false };
        std::atomic<std::uint32_t> s_frameWidth{ 0 };
        std::atomic<std::uint32_t> s_frameHeight{ 0 };

        constexpr double    kNoTiming = -1.0;
        std::atomic<double> s_searchMs{ kNoTiming };
        std::atomic<double> s_saveMs{ kNoTiming };
        std::atomic<double> s_placesMs{ kNoTiming };
        std::atomic<double> s_uploadMs{ kNoTiming };

        std::mutex                             s_lock;
        std::optional<Request>                 s_request;
        std::unordered_map<std::string, Grade> s_index;
        std::vector<Finished>                  s_finished;
        bool                                   s_loadBusy = false;

        std::vector<Place> s_places;
        RE::TESWorldSpace* s_placesWorld = nullptr;
        std::unordered_map<RE::TESWorldSpace*, std::vector<Place>> s_worldPlaces;
        RE::FormID         s_lastMarker  = 0;
        ImVec2             s_lastAim{};
        Clock::time_point  s_lastLook{};

        ID3D11Texture2D*                            s_staging = nullptr;
        Request                                     s_stagingFor;
        std::unordered_map<std::string, Cached>     s_cache;
        std::unordered_map<RE::FormID, std::string> s_keys;
        std::uint64_t                               s_useCount = 0;
        std::string                                 s_wanted;

        double MsSince(Clock::time_point a_start) {
            return std::chrono::duration<double, std::milli>(Clock::now() - a_start).count();
        }

        void ReportTiming(const char* a_part, std::atomic<double>& a_ms) {
            const double ms = a_ms.exchange(kNoTiming);
            if (ms >= 0.0) NavPerf::AddPart("snapshots", a_part, ms);
        }

        std::uint32_t Fnv1a(std::string_view a_text) {
            std::uint32_t hash = 2166136261u;
            for (const unsigned char c : a_text) {
                hash ^= c;
                hash *= 16777619u;
            }
            return hash;
        }

        std::string KeyOf(const RE::TESObjectREFR* a_marker) {
            const auto* file = a_marker ? a_marker->GetFile(0) : nullptr;
            if (!file) return {};
            std::string plugin(file->GetFilename());
            const bool  ascii = std::ranges::all_of(plugin, [](unsigned char c) { return c < 0x80; });
            if (!ascii) plugin = std::format("plugin-{:08x}", Fnv1a(plugin));
            std::ranges::transform(plugin, plugin.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return std::format("{}_{:08x}", plugin, a_marker->GetLocalFormID());
        }

        std::wstring Widen(const std::string& a_utf8) {
            const int    size = static_cast<int>(a_utf8.size());
            std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, a_utf8.data(), size, nullptr, 0), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, a_utf8.data(), size, wide.data(), static_cast<int>(wide.size()));
            return wide;
        }

        std::filesystem::path InDocuments(const std::string& a_rest) {
            wchar_t*      documents = nullptr;
            const HRESULT hr        = SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents);
            std::filesystem::path folder;
            if (SUCCEEDED(hr) && documents) folder = documents;
            CoTaskMemFree(documents);
            if (folder.empty()) return kOldFolder;
            return folder / Widen(a_rest);
        }

        const std::filesystem::path& PictureFolder() {
            static const std::filesystem::path folder = [] {
                std::string picked = Settings::GetSingleton()->pictureFolder;
                std::erase(picked, '"');
                std::ranges::replace(picked, '/', '\\');
                const bool inDocuments = _strnicmp(picked.c_str(), kDocumentsPrefix.data(), kDocumentsPrefix.size()) == 0;
                auto       path        = inDocuments ? InDocuments(picked.substr(kDocumentsPrefix.size())) : std::filesystem::path(Widen(picked));
                const auto text        = path.u8string();
                logger::info("Snapshots: pictures are saved in {}", std::string(text.begin(), text.end()));
                return path;
            }();
            return folder;
        }

        std::string FileNameOf(const std::string& a_key, Grade a_grade) {
            return a_key + (a_grade == Grade::kDraft ? kDraftSuffix : "") + ".jpg";
        }

        std::filesystem::path SavedPathOf(const std::string& a_key, Grade a_grade) {
            const auto name = FileNameOf(a_key, a_grade);
            auto       path = PictureFolder() / name;
            std::error_code ec;
            return std::filesystem::exists(path, ec) ? path : std::filesystem::path(kOldFolder) / name;
        }

        void RemoveDrafts(const std::string& a_key) {
            const auto name = FileNameOf(a_key, Grade::kDraft);
            std::error_code ec;
            std::filesystem::remove(PictureFolder() / name, ec);
            std::filesystem::remove(std::filesystem::path(kOldFolder) / name, ec);
        }

        Grade SavedGrade(const std::string& a_key) {
            std::scoped_lock lock(s_lock);
            const auto it = s_index.find(a_key);
            return it != s_index.end() ? it->second : Grade::kNone;
        }

        void ListFolder(const std::filesystem::path& a_folder, std::unordered_map<std::string, Grade>& a_found) {
            std::error_code ec;
            for (std::filesystem::directory_iterator it(a_folder, ec), end; !ec && it != end; it.increment(ec)) {
                const std::wstring wide = it->path().filename().wstring();
                if (!std::ranges::all_of(wide, [](wchar_t c) { return c < 0x80; })) continue;
                std::string name;
                for (const wchar_t c : wide) name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                if (!name.ends_with(".jpg")) continue;
                name.resize(name.size() - 4);
                Grade grade = Grade::kGood;
                if (name.ends_with(kDraftSuffix)) {
                    name.resize(name.size() - std::strlen(kDraftSuffix));
                    grade = Grade::kDraft;
                }
                auto& saved = a_found[name];
                saved = (std::max)(saved, grade);
            }
        }

        void ListSavedPictures() {
            std::unordered_map<std::string, Grade> found;
            ListFolder(PictureFolder(), found);
            ListFolder(kOldFolder, found);
            logger::info("Snapshots: {} saved pictures", found.size());
            {
                std::scoped_lock lock(s_lock);
                s_index = std::move(found);
            }
            s_indexReady = true;
        }

        void ShowMessage(std::string a_text) {
            SKSE::GetTaskInterface()->AddTask([text = std::move(a_text)] {
                RE::SendHUDMessage::ShowHUDMessage(text.c_str());
            });
        }

        bool Project(const RE::NiPoint3& a_world, float a_w, float a_h, ImVec2& a_px) {
            auto* camera = RE::Main::WorldRootCamera();
            if (!camera) return false;
            float x = 0.0f, y = 0.0f, depth = 0.0f;
            if (!RE::NiCamera::WorldPtToScreenPt3(camera->GetRuntimeData().worldToCam, camera->GetRuntimeData2().port,
                                                  a_world, x, y, depth, 1e-5f))
                return false;
            if (depth <= 0.0f) return false;
            a_px = ImVec2(x * a_w, (1.0f - y) * a_h);
            return true;
        }

        bool SharesCoordinates(RE::TESWorldSpace* a_world) {
            const auto offset = RimMarkerSource::RootOffset(a_world);
            return offset.x == 0.0f && offset.y == 0.0f;
        }

        const std::vector<Place>& PlacesIn(RE::TESWorldSpace* a_world) {
            auto& places = s_worldPlaces[a_world];
            if (!places.empty()) return places;
            a_world->persistentCell->ForEachReference([&places](RE::TESObjectREFR* a_ref) {
                const auto* extra = a_ref ? a_ref->extraList.GetByType<RE::ExtraMapMarker>() : nullptr;
                if (extra && extra->mapData) places.push_back({ a_ref->GetFormID(), a_ref->GetPosition() });
                return RE::BSContainer::ForEachResult::kContinue;
            });
            return places;
        }

        void ListPlaces(RE::TESWorldSpace* a_world) {
            const auto start = Clock::now();
            s_places.clear();
            s_placesWorld = a_world;
            auto* data = RE::TESDataHandler::GetSingleton();
            if (!data) return;
            auto*      root         = CompassHook::RootWorld(a_world);
            const bool playerShares = SharesCoordinates(a_world);
            for (auto* world : data->GetFormArray<RE::TESWorldSpace>()) {
                if (!world || !world->persistentCell || CompassHook::RootWorld(world) != root) continue;
                if (world != a_world && !(playerShares && SharesCoordinates(world))) continue;
                const auto& places = PlacesIn(world);
                s_places.insert(s_places.end(), places.begin(), places.end());
            }
            s_placesMs = MsSince(start);
        }

        void ListPlacesIfNeeded(RE::TESWorldSpace* a_world) {
            if (!s_newGame.exchange(false) && a_world == s_placesWorld) return;
            s_lastMarker = 0;
            ListPlaces(a_world);
        }

        bool IsGoodLight() {
            auto* sky      = RE::Sky::GetSingleton();
            auto* calendar = RE::Calendar::GetSingleton();
            if (!sky || !calendar) return false;
            const float dayStart = (sky->GetSunriseBegin() + sky->GetSunriseEnd()) * 0.5f;
            const float dayEnd   = (sky->GetSunsetBegin() + sky->GetSunsetEnd()) * 0.5f;
            const float hour     = calendar->GetHour();
            return hour >= dayStart && hour <= dayEnd && !sky->IsRaining() && !sky->IsSnowing();
        }

        bool IsCalmMoment(RE::PlayerCharacter* a_player) {
            if (a_player->IsInCombat()) return false;
            const auto* state = a_player->AsActorState();
            if (!state || state->IsWeaponDrawn() || state->IsSwimming()) return false;
            const auto* camera = RE::PlayerCamera::GetSingleton();
            return camera && (camera->IsInFirstPerson() || camera->IsInThirdPerson());
        }

        bool IsInSight(RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to) {
            auto* world = a_cell->GetbhkWorld();
            if (!world) return false;
            const float scale = RE::bhkWorld::GetWorldScale();
            RE::bhkPickData pick;
            pick.rayInput.from = a_from * scale;
            pick.rayInput.to   = a_to * scale;
            pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
            if (!world->PickObject(pick) || !pick.rayOutput.HasHit()) return true;
            return pick.rayOutput.hitFraction >= kSightShare;
        }

        D3D11_BOX CropAround(const ImVec2& a_aim, float a_w, float a_h) {
            const float width  = (std::min)(a_w, a_h * kAspect) * kCropShare;
            const float height = width / kAspect;
            const float left   = std::clamp(a_aim.x - width * kSubjectX, 0.0f, a_w - width);
            const float top    = std::clamp(a_aim.y - height * kSubjectY, 0.0f, a_h - height);
            return { static_cast<UINT>(left), static_cast<UINT>(top), 0,
                     static_cast<UINT>(left + width), static_cast<UINT>(top + height), 1 };
        }

        struct Candidate {
            RE::TESObjectREFR* ref = nullptr;
            std::string        key;
            RE::NiPoint3       target;
            ImVec2             aim{};
            float              offCentre = 0.0f;
        };

        bool IsWalledCity(RE::MARKER_TYPE a_type) {
            using enum RE::MARKER_TYPE;
            return a_type == kCity || a_type == kWhiterunCapitol || a_type == kSolitudeCapitol || a_type == kWindhelmCapitol ||
                   a_type == kRiftenCapitol || a_type == kMarkarthCapitol;
        }

        bool IsInWindow(const ShotWindow& a_window, float a_distance, float a_x, float a_y) {
            return a_distance >= a_window.minDistance && a_distance <= a_window.maxDistance && a_x >= a_window.left &&
                   a_x <= a_window.right && a_y >= a_window.top && a_y <= a_window.bottom;
        }

        RE::TESObjectREFR* DiscoveredMarker(const Place& a_place) {
            auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_place.formID);
            if (!ref || ref->IsDisabled() || ref->IsDeleted()) return nullptr;
            const auto* extra = ref->extraList.GetByType<RE::ExtraMapMarker>();
            const bool  found = extra && extra->mapData && extra->mapData->flags.all(RE::MapMarkerData::Flag::kCanTravelTo);
            return found ? ref : nullptr;
        }

        std::vector<Candidate> FindCandidates(const RE::NiPoint3& a_eye, bool a_insideCity, bool a_manual, Grade a_grade) {
            const float w = static_cast<float>(s_frameWidth.load());
            const float h = static_cast<float>(s_frameHeight.load());
            std::vector<Candidate> found;
            for (const auto& place : s_places) {
                const float distance = a_eye.GetDistance(place.position);
                if (distance > kKeyWindow.maxDistance) continue;

                Candidate candidate;
                candidate.ref = DiscoveredMarker(place);
                if (!candidate.ref) continue;
                const auto* extra = candidate.ref->extraList.GetByType<RE::ExtraMapMarker>();
                const bool city = IsWalledCity(extra->mapData->type.get());
                if (!a_manual && city && a_insideCity) continue;
                candidate.key = KeyOf(candidate.ref);
                if (candidate.key.empty()) continue;
                if (!a_manual && SavedGrade(candidate.key) >= a_grade) continue;

                candidate.target = place.position;
                candidate.target.z += city ? kCityAimHeight : kAimHeight;
                if (!Project(candidate.target, w, h, candidate.aim)) continue;
                const float x = candidate.aim.x / w, y = candidate.aim.y / h;
                if (!IsInWindow(a_manual ? kKeyWindow : city ? kCityWindow : kAutoWindow, distance, x, y)) {
                    if (city && Settings::GetSingleton()->snapshotLog)
                        logger::info("Snapshots: city {} skipped, distance {:.0f}, screen {:.2f} {:.2f}", candidate.key, distance, x, y);
                    continue;
                }

                candidate.offCentre = (x - kSubjectX) * (x - kSubjectX) + (y - kSubjectY) * (y - kSubjectY);
                found.push_back(std::move(candidate));
            }
            std::ranges::sort(found, {}, &Candidate::offCentre);
            return found;
        }

        ImVec2 ScreenCentreAim() {
            const float w          = static_cast<float>(s_frameWidth.load());
            const float h          = static_cast<float>(s_frameHeight.load());
            const float cropHeight = (std::min)(w, h * kAspect) * kCropShare / kAspect;
            return { w * 0.5f, h * 0.5f - cropHeight * (0.5f - kSubjectY) };
        }

        std::optional<Candidate> PlaceStandingAt(const RE::NiPoint3& a_eye) {
            std::optional<Candidate> found;
            float nearest = kStandingAtDistance;
            for (const auto& place : s_places) {
                const float distance = a_eye.GetDistance(place.position);
                if (distance >= nearest) continue;
                Candidate candidate;
                candidate.ref = DiscoveredMarker(place);
                candidate.key = KeyOf(candidate.ref);
                if (candidate.key.empty()) continue;
                candidate.aim = ScreenCentreAim();
                nearest       = distance;
                found         = std::move(candidate);
            }
            return found;
        }

        bool IsUndiscoveredPlaceInView(const RE::NiPoint3& a_eye) {
            const float w = static_cast<float>(s_frameWidth.load());
            const float h = static_cast<float>(s_frameHeight.load());
            return std::ranges::any_of(s_places, [&](const Place& a_place) {
                const float distance = a_eye.GetDistance(a_place.position);
                if (distance > kKeyWindow.maxDistance || DiscoveredMarker(a_place)) return false;
                const auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_place.formID);
                if (!ref || ref->IsDisabled() || ref->IsDeleted()) return false;
                RE::NiPoint3 target = a_place.position;
                target.z += kAimHeight;
                ImVec2 aim{};
                const auto& window = distance > kStandingAtDistance ? kFarUndiscoveredWindow : kKeyWindow;
                return Project(target, w, h, aim) && IsInWindow(window, distance, aim.x / w, aim.y / h);
            });
        }

        std::string PlaceTooFarAway(const RE::NiPoint3& a_eye) {
            const float w = static_cast<float>(s_frameWidth.load());
            const float h = static_cast<float>(s_frameHeight.load());
            float       nearest = kTooFarHintDistance;
            std::string name;
            for (const auto& place : s_places) {
                const float distance = a_eye.GetDistance(place.position);
                if (distance <= kKeyWindow.maxDistance || distance >= nearest) continue;
                const auto* ref = DiscoveredMarker(place);
                if (!ref) continue;
                const auto* extra = ref->extraList.GetByType<RE::ExtraMapMarker>();
                const char* placeName = extra->mapData->locationName.GetFullName();
                ImVec2      aim{};
                if (!placeName || !*placeName || !Project(place.position, w, h, aim)) continue;
                if (!IsInWindow(kTooFarWindow, distance, aim.x / w, aim.y / h)) continue;
                nearest = distance;
                name    = placeName;
            }
            return name;
        }

        bool IsSteady(const Candidate& a_candidate) {
            const float dx    = a_candidate.aim.x - s_lastAim.x;
            const float dy    = a_candidate.aim.y - s_lastAim.y;
            const float limit = kSteadyShare * static_cast<float>(s_frameHeight.load());
            const auto  now   = Clock::now();
            const bool  same  = a_candidate.ref->GetFormID() == s_lastMarker && now - s_lastLook <= kSteadyMaxAge;
            s_lastMarker = a_candidate.ref->GetFormID();
            s_lastAim    = a_candidate.aim;
            s_lastLook   = now;
            return same && dx * dx + dy * dy <= limit * limit;
        }

        void DropStaleRequest() {
            std::scoped_lock lock(s_lock);
            if (!s_request || Clock::now() - s_request->made <= kRequestMaxAge) return;
            s_request.reset();
            s_shotBusy = false;
        }

        void SendRequest(const Candidate& a_chosen, Grade a_grade, bool a_manual) {
            Request request;
            request.key    = a_chosen.key;
            request.box    = CropAround(a_chosen.aim, static_cast<float>(s_frameWidth.load()), static_cast<float>(s_frameHeight.load()));
            request.grade  = a_grade;
            request.manual = a_manual;
            request.made   = Clock::now();
            const auto* extra = a_chosen.ref->extraList.GetByType<RE::ExtraMapMarker>();
            if (const char* name = extra->mapData->locationName.GetFullName()) request.name = name;
            std::scoped_lock lock(s_lock);
            s_shotBusy = true;
            s_request  = std::move(request);
        }

        void Pick(bool a_manual) {
            DropStaleRequest();
            if (s_shotBusy || !s_indexReady || s_frameWidth == 0) return;
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* cell   = player ? player->GetParentCell() : nullptr;
            auto* world  = player ? player->GetWorldspace() : nullptr;
            auto* camera = RE::Main::WorldRootCamera();
            if (!cell || !world || !camera || !cell->IsExteriorCell() || MenuUtils::ShouldBlockOverlay()) return;
            if (!a_manual && !IsCalmMoment(player)) return;
            ListPlacesIfNeeded(world);

            const Grade grade      = a_manual || IsGoodLight() ? Grade::kGood : Grade::kDraft;
            const auto  eye        = camera->world.translate;
            const auto  candidates = FindCandidates(eye, world->parentWorld != nullptr, a_manual, grade);
            const bool  verbose    = Settings::GetSingleton()->snapshotLog;

            const Candidate* chosen = nullptr;
            int checks = 0;
            for (const auto& candidate : candidates) {
                if (a_manual || IsInSight(cell, eye, candidate.target)) {
                    chosen = &candidate;
                    break;
                }
                if (verbose) logger::info("Snapshots: {} is out of sight", candidate.key);
                if (++checks >= kMaxSightChecks) break;
            }
            if (!chosen) {
                if (a_manual) {
                    if (IsUndiscoveredPlaceInView(eye)) {
                        ShowMessage(LocalizationManager::Get("Snapshots.NotDiscovered"));
                        return;
                    }
                    if (const auto here = PlaceStandingAt(eye)) {
                        SendRequest(*here, grade, a_manual);
                        return;
                    }
                    const std::string farPlace = PlaceTooFarAway(eye);
                    ShowMessage(farPlace.empty() ? LocalizationManager::Get("Snapshots.NothingInView")
                                                 : LocalizationManager::Format("Snapshots.TooFar", farPlace));
                }
                return;
            }
            if (!a_manual && !IsSteady(*chosen)) {
                if (verbose) logger::info("Snapshots: {} waits for a steady view", chosen->key);
                return;
            }
            SendRequest(*chosen, grade, a_manual);
        }

        bool WriteJpeg(const DirectX::Image& a_image, const std::filesystem::path& a_path) {
            auto setQuality = [](IPropertyBag2* a_props) {
                PROPBAG2 option{};
                option.pstrName = const_cast<wchar_t*>(L"ImageQuality");
                VARIANT value{};
                value.vt     = VT_R4;
                value.fltVal = kJpegQuality;
                a_props->Write(1, &option, &value);
            };
            return SUCCEEDED(DirectX::SaveToWICFile(a_image, DirectX::WIC_FLAGS_NONE, DirectX::GetWICCodec(DirectX::WIC_CODEC_JPEG),
                                                    a_path.c_str(), nullptr, setQuality));
        }

        bool AddMips(const DirectX::Image& a_image, DirectX::ScratchImage& a_out) {
            constexpr std::size_t kFullChain = 0;
            return SUCCEEDED(DirectX::GenerateMipMaps(a_image, DirectX::TEX_FILTER_LINEAR, kFullChain, a_out));
        }

        void MakeOpaque(const DirectX::Image& a_image) {
            for (std::size_t y = 0; y < a_image.height; ++y) {
                auto* row = a_image.pixels + y * a_image.rowPitch;
                for (std::size_t x = 0; x < a_image.width; ++x) row[x * 4 + 3] = 0xFF;
            }
        }

        void Upload(ID3D11Device* a_device, Finished& a_done) {
            const auto start = Clock::now();
            const HRESULT hr = DirectX::CreateShaderResourceView(a_device, a_done.image.GetImages(), a_done.image.GetImageCount(),
                                                                 a_done.image.GetMetadata(), a_done.srv.ReleaseAndGetAddressOf());
            if (FAILED(hr)) return;
            a_done.image.Release();
            s_uploadMs = MsSince(start);
        }

        void UploadOnWorker(Finished& a_done) {
            auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
            auto* device   = renderer ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder) : nullptr;
            if (device && !(device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)) Upload(device, a_done);
        }

        void SavePicture(DirectX::ScratchImage a_frame, Request a_request) {
            const auto start = Clock::now();
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            DirectX::ScratchImage sized;
            Finished done;
            done.key = a_request.key;
            std::error_code ec;
            std::filesystem::create_directories(PictureFolder(), ec);
            MakeOpaque(*a_frame.GetImage(0, 0, 0));
            const bool ready = SUCCEEDED(DirectX::Resize(*a_frame.GetImage(0, 0, 0), kWidthPx, kHeightPx, DirectX::TEX_FILTER_FANT, sized)) &&
                               AddMips(*sized.GetImage(0, 0, 0), done.image);
            if (ready && WriteJpeg(*sized.GetImage(0, 0, 0), PictureFolder() / FileNameOf(a_request.key, a_request.grade))) {
                if (a_request.grade == Grade::kGood) RemoveDrafts(a_request.key);
                logger::info("Snapshots: saved {} for {}, {}", a_request.key, a_request.name,
                             a_request.grade == Grade::kGood ? "good" : "draft");
                UploadOnWorker(done);
                {
                    std::scoped_lock lock(s_lock);
                    s_index[a_request.key] = a_request.grade;
                    s_finished.push_back(std::move(done));
                }
                ShowMessage(LocalizationManager::Format("Snapshots.Taken", a_request.name));
            } else {
                s_saveFailed = true;
                logger::warn("Snapshots: saving {} failed, automatic pictures are off for this session", a_request.key);
            }
            s_saveMs   = MsSince(start);
            s_shotBusy = false;
            if (SUCCEEDED(com)) CoUninitialize();
        }

        void LoadPicture(std::string a_key, Grade a_grade) {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            DirectX::ScratchImage file;
            Finished done;
            done.key      = a_key;
            done.fromDisk = true;
            const auto flags = DirectX::WIC_FLAGS_FORCE_RGB | DirectX::WIC_FLAGS_IGNORE_SRGB;
            const bool ok = SUCCEEDED(DirectX::LoadFromWICFile(SavedPathOf(a_key, a_grade).c_str(), flags, nullptr, file)) &&
                            AddMips(*file.GetImage(0, 0, 0), done.image);
            if (ok) UploadOnWorker(done);
            {
                std::scoped_lock lock(s_lock);
                if (ok) {
                    s_finished.push_back(std::move(done));
                } else if (const auto it = s_index.find(a_key); it != s_index.end() && it->second == a_grade) {
                    s_index.erase(it);
                    logger::warn("Snapshots: {} could not be read", a_key);
                }
                s_loadBusy = false;
            }
            if (SUCCEEDED(com)) CoUninitialize();
        }

        bool IsSupportedFormat(DXGI_FORMAT a_format) {
            return a_format == DXGI_FORMAT_R8G8B8A8_UNORM || a_format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                   a_format == DXGI_FORMAT_B8G8R8A8_UNORM || a_format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        }

        ID3D11Texture2D* GetBackbuffer(RE::BSGraphics::Renderer* a_renderer) {
            auto* swapChain = reinterpret_cast<IDXGISwapChain*>(a_renderer->GetRuntimeData().renderWindows[0].swapChain);
            ID3D11Texture2D* backbuffer = nullptr;
            if (!swapChain || FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backbuffer))))
                return nullptr;
            return backbuffer;
        }

        void ReadFrameSize(RE::BSGraphics::Renderer* a_renderer) {
            auto* backbuffer = GetBackbuffer(a_renderer);
            if (!backbuffer) return;
            D3D11_TEXTURE2D_DESC desc{};
            backbuffer->GetDesc(&desc);
            backbuffer->Release();
            s_frameWidth  = desc.Width;
            s_frameHeight = desc.Height;
            if (!IsSupportedFormat(desc.Format) || desc.SampleDesc.Count > 1) {
                s_formatRefused = true;
                logger::warn("Snapshots: screen format {} with {} samples is not supported, no new pictures this session",
                             static_cast<int>(desc.Format), desc.SampleDesc.Count);
            }
        }

        void CopyRequestedFrame() {
            if (s_staging) return;
            Request request;
            {
                std::scoped_lock lock(s_lock);
                if (!s_request) return;
                request = std::move(*s_request);
                s_request.reset();
            }
            NavPerf::Laps laps("snapshots", "copy");
            auto* renderer   = RE::BSGraphics::Renderer::GetSingleton();
            auto* backbuffer = renderer ? GetBackbuffer(renderer) : nullptr;
            if (!backbuffer) {
                s_shotBusy = false;
                return;
            }
            D3D11_TEXTURE2D_DESC desc{};
            backbuffer->GetDesc(&desc);
            const bool usable = Clock::now() - request.made <= kRequestMaxAge &&
                                request.box.right <= desc.Width && request.box.bottom <= desc.Height;
            desc.Width          = request.box.right - request.box.left;
            desc.Height         = request.box.bottom - request.box.top;
            desc.MipLevels      = 1;
            desc.ArraySize      = 1;
            desc.Usage          = D3D11_USAGE_STAGING;
            desc.BindFlags      = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.MiscFlags      = 0;
            auto* device  = reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder);
            auto* context = reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context);
            if (usable && SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &s_staging))) {
                context->CopySubresourceRegion(s_staging, 0, 0, 0, 0, backbuffer, 0, &request.box);
                s_stagingFor = std::move(request);
            } else {
                s_staging  = nullptr;
                s_shotBusy = false;
            }
            backbuffer->Release();
        }

        void ReadCopiedFrame(ID3D11DeviceContext* a_context) {
            if (!s_staging) return;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const HRESULT hr = a_context->Map(s_staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
            NavPerf::Laps laps("snapshots", "readback");

            D3D11_TEXTURE2D_DESC desc{};
            s_staging->GetDesc(&desc);
            DirectX::ScratchImage frame;
            bool copied = false;
            if (SUCCEEDED(hr)) {
                if (SUCCEEDED(frame.Initialize2D(DirectX::MakeLinear(desc.Format), desc.Width, desc.Height, 1, 1))) {
                    const auto* image = frame.GetImage(0, 0, 0);
                    for (UINT y = 0; y < desc.Height; ++y) {
                        std::memcpy(image->pixels + y * image->rowPitch, static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch,
                                    static_cast<std::size_t>(desc.Width) * 4);
                    }
                    copied = true;
                }
                a_context->Unmap(s_staging, 0);
            }
            s_staging->Release();
            s_staging = nullptr;
            if (copied) {
                std::thread(SavePicture, std::move(frame), std::move(s_stagingFor)).detach();
            } else {
                s_shotBusy = false;
            }
            s_stagingFor = {};
        }

        void ShowFinished(ID3D11Device* a_device) {
            std::vector<Finished> ready;
            {
                std::scoped_lock lock(s_lock);
                ready.swap(s_finished);
            }
            for (auto& done : ready) {
                const auto old = s_cache.find(done.key);
                if (done.fromDisk && old != s_cache.end()) continue;
                if (!done.srv) Upload(a_device, done);
                if (!done.srv) {
                    std::scoped_lock lock(s_lock);
                    s_index.erase(done.key);
                    continue;
                }
                if (old != s_cache.end()) old->second.srv->Release();
                s_cache[done.key] = { done.srv.Detach(), ++s_useCount };
            }
            while (s_cache.size() > kMaxCached) {
                const auto oldest = std::ranges::min_element(s_cache, {}, [](const auto& a_item) { return a_item.second.lastUsed; });
                oldest->second.srv->Release();
                s_cache.erase(oldest);
            }
        }

        void LoadWantedPicture() {
            if (s_wanted.empty()) return;
            const std::string key   = std::exchange(s_wanted, {});
            const Grade       grade = SavedGrade(key);
            if (grade == Grade::kNone || s_cache.contains(key)) return;
            {
                std::scoped_lock lock(s_lock);
                if (s_loadBusy) return;
                s_loadBusy = true;
            }
            std::thread(LoadPicture, key, grade).detach();
        }

        bool IsPictureKeyPressed(const Settings& a_settings) {
            static bool wasDown = false;
            const int   vk      = InputHandler::DIKToVK(a_settings.takePictureKey);
            const bool  down    = vk != 0 && ModifierMatches(a_settings.takePictureModifier) && (GetAsyncKeyState(vk) & 0x8000) != 0;
            const bool  pressed = down && !wasDown;
            wasDown = down;
            return pressed && !SettingsMenu::IsVisible();
        }

        void PickWhenDue() {
            const auto* settings = Settings::GetSingleton();
            const bool  asked    = s_pictureAsked.exchange(false);
            const bool  pressed  = IsPictureKeyPressed(*settings) || asked;
            if (!settings->markerImageEnabled || settings->HoverMinimalAtPin() || s_formatRefused) return;
            static Clock::time_point last{};
            const bool due = settings->autoPictures && !s_saveFailed && Clock::now() - last >= kPickInterval;
            if (!pressed && !due) return;
            auto* tasks = SKSE::GetTaskInterface();
            if (!tasks || s_pickQueued.exchange(true)) return;
            last = Clock::now();
            tasks->AddTask([pressed] {
                const auto start = Clock::now();
                Pick(pressed);
                s_searchMs   = MsSince(start);
                s_pickQueued = false;
            });
        }

        struct PreUICapture {
            static void thunk(void* a_graphics, std::uint8_t a_flags) {
                func(a_graphics, a_flags);
                const auto* blur = RE::UIBlurManager::GetSingleton();
                if (blur && blur->blurCount != 0) return;
                CopyRequestedFrame();
            }
            static inline REL::Relocation<decltype(thunk)> func;
        };
    }

    void InstallCaptureHook() {
        REL::Relocation<std::uintptr_t> site{ REL::RelocationID(35556, 36555), REL::Relocate(0x39F, 0x365) };
        if (*reinterpret_cast<const std::uint8_t*>(site.address()) != 0xE8) {
            logger::warn("Snapshots: the capture call is patched by another mod, no new pictures");
            return;
        }
        PreUICapture::func = SKSE::GetTrampoline().write_call<5>(site.address(), PreUICapture::thunk);
        s_hooked = true;
        logger::info("Snapshots: capture hook installed");
    }

    void Init() {
        std::thread(ListSavedPictures).detach();
    }

    void OnGameLoaded() {
        s_newGame = true;
        const auto* settings = Settings::GetSingleton();
        if (s_hooked && settings->markerImageEnabled && settings->autoPictures) {
            SKSE::GetTaskInterface()->AddTask([] {
                auto* player = RE::PlayerCharacter::GetSingleton();
                if (auto* world = player ? player->GetWorldspace() : nullptr) ListPlacesIfNeeded(world);
            });
        }
        std::scoped_lock lock(s_lock);
        if (!s_request) return;
        s_request.reset();
        s_shotBusy = false;
    }

    void RequestPicture() {
        s_pictureAsked = true;
    }

    void OnFrame() {
        auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
        if (!renderer) return;
        auto* device  = reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder);
        auto* context = reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context);
        if (!device || !context) return;
        ReportTiming("search", s_searchMs);
        ReportTiming("places", s_placesMs);
        ReportTiming("upload", s_uploadMs);
        ReportTiming("save", s_saveMs);
        ShowFinished(device);
        LoadWantedPicture();
        if (!s_hooked) return;
        if (!s_formatRefused) ReadFrameSize(renderer);
        ReadCopiedFrame(context);
        PickWhenDue();
    }

    Picture Get(RE::FormID a_markerID) {
        auto [known, added] = s_keys.try_emplace(a_markerID);
        if (added) known->second = KeyOf(RE::TESForm::LookupByID<RE::TESObjectREFR>(a_markerID));
        const std::string& key = known->second;
        if (key.empty() || SavedGrade(key) == Grade::kNone) return {};
        if (const auto it = s_cache.find(key); it != s_cache.end()) {
            it->second.lastUsed = ++s_useCount;
            return { it->second.srv, true };
        }
        s_wanted = key;
        return { nullptr, true };
    }
}
