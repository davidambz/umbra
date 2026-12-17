// Umbra
// Copyright (C) 2026 David Ambrozio
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "engines/audio_device_watcher.h"

#include <mmdeviceapi.h>
#include <wrl/client.h>

namespace umbra {

namespace {

class NotificationClient : public IMMNotificationClient {
   public:
    explicit NotificationClient(AudioDeviceWatcher& watcher) : watcher_(watcher) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = InterlockedDecrement(&refs_);
        if (refs == 0) {
            delete this;
        }
        return refs;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IMMNotificationClient)) {
            *out = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role,
                                                     LPCWSTR /*deviceId*/) override {
        // VideoAudioTrack opens eRender/eConsole, so that's the default
        // that matters.
        if (flow == eRender && role == eConsole) {
            watcher_.onDefaultChanged();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR /*deviceId*/) override {
        watcher_.onAnyChange();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR /*deviceId*/) override {
        watcher_.onAnyChange();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR /*deviceId*/, DWORD /*state*/) override {
        watcher_.onAnyChange();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR /*deviceId*/,
                                                     const PROPERTYKEY /*key*/) override {
        return S_OK;
    }

   private:
    AudioDeviceWatcher& watcher_;
    LONG refs_ = 1;
};

}  // namespace

AudioDeviceWatcher& AudioDeviceWatcher::instance() {
    // Leaked on purpose, see the header.
    static AudioDeviceWatcher* watcher = new AudioDeviceWatcher();
    return *watcher;
}

AudioDeviceWatcher::AudioDeviceWatcher() {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator)))) {
        // No notifications: VideoEngine still retries on its own backoff.
        return;
    }
    auto* client = new NotificationClient(*this);
    if (SUCCEEDED(enumerator->RegisterEndpointNotificationCallback(client))) {
        // The enumerator must stay alive for the registration to hold;
        // both are leaked along with this watcher.
        enumerator.Detach();
    } else {
        client->Release();
    }
}

AudioDeviceWatcher::Snapshot AudioDeviceWatcher::snapshot() const {
    return Snapshot{defaultChanges_.load(), anyChanges_.load()};
}

void AudioDeviceWatcher::onDefaultChanged() {
    defaultChanges_.fetch_add(1);
    anyChanges_.fetch_add(1);
}

void AudioDeviceWatcher::onAnyChange() { anyChanges_.fetch_add(1); }

}  // namespace umbra
