/**
 * @file src/platform/windows/mic_sink.cpp
 * @brief Steam Streaming Microphone as the client's microphone (see mic_sink.h).
 */
#include "mic_sink.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include <mmdeviceapi.h>
#include <propsys.h>

// After mmdeviceapi.h
#include "PolicyConfig.h"
#include "mic_write.h"
#include "misc.h"
#include "src/logging.h"

using namespace std::literals;

namespace platf::mic {
  namespace {

    const PROPERTYKEY friendly_name_key = {
      {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
      14
    };

    constexpr std::array<ERole, 3> roles {eConsole, eMultimedia, eCommunications};
    constexpr auto steam_microphone = L"steam streaming microphone"sv;

    // COM work on a thread of its own in the MTA: the caller (the control stream's thread, or session
    // teardown) may be in no apartment or in an STA, and the WASAPI objects made here are used from the
    // writer's render thread, which is in the MTA too.
    void in_mta(const std::function<void()> &work) {
      std::thread([&work] {
        const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_SPEED_OVER_MEMORY);
        work();
        if (SUCCEEDED(hr)) {
          CoUninitialize();
        }
      }).join();
    }

    template<class T>
    void release(T *p) {
      p->Release();
    }

    template<class T>
    using com_t = util::safe_ptr<T, release<T>>;

    std::wstring lower(std::wstring text) {
      std::transform(text.begin(), text.end(), text.begin(), ::towlower);
      return text;
    }

    std::wstring id_of(IMMDevice *device) {
      LPWSTR id = nullptr;
      if (FAILED(device->GetId(&id)) || !id) {
        return {};
      }
      std::wstring result(id);
      CoTaskMemFree(id);
      return result;
    }

    std::wstring name_of(IMMDevice *device) {
      IPropertyStore *raw = nullptr;
      if (FAILED(device->OpenPropertyStore(STGM_READ, &raw)) || !raw) {
        return {};
      }
      com_t<IPropertyStore> store(raw);
      PROPVARIANT value;
      PropVariantInit(&value);
      std::wstring name;
      if (SUCCEEDED(store->GetValue(friendly_name_key, &value)) && value.vt == VT_LPWSTR && value.pwszVal) {
        name = value.pwszVal;
      }
      PropVariantClear(&value);
      return name;
    }

    // The default capture devices and Steam's microphone among the active ones.
    struct capture_state_t {
      std::array<std::wstring, roles.size()> defaults;
      std::wstring steam_id;
      std::wstring steam_name;
    };

    capture_state_t read_capture_state() {
      capture_state_t state;
      IMMDeviceEnumerator *raw_enum = nullptr;
      if (FAILED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, IID_IMMDeviceEnumerator, (void **) &raw_enum)) || !raw_enum) {
        return state;
      }
      com_t<IMMDeviceEnumerator> devices(raw_enum);
      for (std::size_t i = 0; i < roles.size(); ++i) {
        IMMDevice *raw = nullptr;
        if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eCapture, roles[i], &raw)) && raw) {
          com_t<IMMDevice> device(raw);
          state.defaults[i] = id_of(device.get());
        }
      }
      IMMDeviceCollection *raw_list = nullptr;
      if (FAILED(devices->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &raw_list)) || !raw_list) {
        return state;
      }
      com_t<IMMDeviceCollection> list(raw_list);
      UINT count = 0;
      list->GetCount(&count);
      for (UINT i = 0; i < count; ++i) {
        IMMDevice *raw = nullptr;
        if (FAILED(list->Item(i, &raw)) || !raw) {
          continue;
        }
        com_t<IMMDevice> device(raw);
        auto name = name_of(device.get());
        if (lower(name).find(steam_microphone) != std::wstring::npos) {
          state.steam_id = id_of(device.get());
          state.steam_name = std::move(name);
          break;
        }
      }
      return state;
    }

    // Makes `id` the default for every role it isn't yet; true when one changed.
    bool make_default(const capture_state_t &state, const std::wstring &id) {
      com_t<IPolicyConfig> policy;
      bool changed = false;
      for (std::size_t i = 0; i < roles.size(); ++i) {
        if (id.empty() || state.defaults[i] == id) {
          continue;
        }
        if (!policy) {
          IPolicyConfig *raw = nullptr;
          if (FAILED(CoCreateInstance(CLSID_CPolicyConfigClient, nullptr, CLSCTX_ALL, IID_IPolicyConfig, (void **) &raw)) || !raw) {
            return changed;
          }
          policy.reset(raw);
        }
        changed |= SUCCEEDED(policy->SetDefaultEndpoint(id.c_str(), roles[i]));
      }
      return changed;
    }

    class steam_sink_t: public sink_t {
    public:
      ~steam_sink_t() override {
        {
          std::lock_guard lock(mutex_);
          quit_ = true;
        }
        wake_.notify_all();
        if (watch_.joinable()) {
          watch_.join();
        }
        in_mta([this] {
          writer_.reset();
          // Back to what was default before, role by role, unless that device is gone.
          com_t<IPolicyConfig> policy;
          IPolicyConfig *raw = nullptr;
          if (FAILED(CoCreateInstance(CLSID_CPolicyConfigClient, nullptr, CLSCTX_ALL, IID_IPolicyConfig, (void **) &raw)) || !raw) {
            return;
          }
          policy.reset(raw);
          for (std::size_t i = 0; i < roles.size(); ++i) {
            if (!previous_[i].empty() && previous_[i] != steam_id_) {
              policy->SetDefaultEndpoint(previous_[i].c_str(), roles[i]);
            }
          }
          BOOST_LOG(info) << "[mic] default microphone restored"sv;
        });
      }

      bool open() {
        bool ok = false;
        in_mta([this, &ok] {
          auto writer = std::make_unique<platf::audio::mic_write_wasapi_t>();
          writer->requested_device_name = "Steam Streaming Microphone";
          writer->autodetect_patterns = {L"Speakers (Steam Streaming Microphone)", L"Steam Streaming Microphone"};
          if (writer->init() != 0) {
            return;
          }
          writer_ = std::move(writer);

          const auto state = read_capture_state();
          if (state.steam_id.empty()) {
            BOOST_LOG(warning) << "[mic] no Steam Streaming Microphone capture device; games won't hear the client unless one is chosen"sv;
            ok = true;
            return;
          }
          previous_ = state.defaults;
          steam_id_ = state.steam_id;
          make_default(state, steam_id_);
          BOOST_LOG(info) << "[mic] default microphone is now "sv << platf::to_utf8(state.steam_name);
          ok = true;
        });
        if (ok && !steam_id_.empty()) {
          watch_ = std::thread([this] {
            watch();
          });
        }
        return ok;
      }

      bool write(const float *mono, std::uint32_t frames) override {
        return writer_ && writer_->write_pcm(mono, frames) == 0;
      }

    private:
      // A device that arrives during the session can take the default (a virtual DualSense's microphone
      // does, a second or two after the session starts): Steam's is made the default again.
      void watch() {
        const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_SPEED_OVER_MEMORY);
        std::unique_lock lock(mutex_);
        while (!wake_.wait_for(lock, 2s, [this] {
          return quit_;
        })) {
          const auto state = read_capture_state();
          if (make_default(state, steam_id_)) {
            BOOST_LOG(info) << "[mic] another device took the default microphone; Steam's is the default again"sv;
          }
        }
        if (SUCCEEDED(hr)) {
          CoUninitialize();
        }
      }

      std::unique_ptr<platf::audio::mic_write_wasapi_t> writer_;
      std::array<std::wstring, roles.size()> previous_;
      std::wstring steam_id_;
      std::mutex mutex_;
      std::condition_variable wake_;
      bool quit_ = false;
      std::thread watch_;
    };

  }  // namespace

  std::unique_ptr<sink_t> open_steam_microphone() {
    auto sink = std::make_unique<steam_sink_t>();
    if (!sink->open()) {
      return nullptr;
    }
    return sink;
  }

}  // namespace platf::mic
