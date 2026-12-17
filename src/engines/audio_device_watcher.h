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

#pragma once

#include <atomic>

namespace umbra {

// Counts audio-endpoint changes Windows reports (IMMNotificationClient),
// so VideoEngine can follow the user switching their default output
// device and retry opening audio as soon as a device appears — instead of
// staying on the old device until it fails, or polling for one that may
// never come. One process-wide registration shared by every VideoEngine;
// the callbacks arrive on a system thread and only bump atomic counters,
// which the render thread reads through snapshot().
//
// Windows-only, verified manually (see TESTING.md) — this is a thin
// wrapper around a system notification with no logic of its own to unit
// test; what VideoEngine does with the counts (RetryBackoff) is tested.
class AudioDeviceWatcher {
   public:
    struct Snapshot {
        // The default render/console device changed.
        unsigned long defaultChanges = 0;
        // Any endpoint was added, removed, changed state, or became the
        // default — a superset of defaultChanges.
        unsigned long anyChanges = 0;
    };

    // Registers with the system on first use. Deliberately never torn
    // down: unregistering from a static destructor would run after COM
    // has been uninitialized at process exit.
    static AudioDeviceWatcher& instance();

    Snapshot snapshot() const;

    void onDefaultChanged();
    void onAnyChange();

   private:
    AudioDeviceWatcher();

    std::atomic<unsigned long> defaultChanges_{0};
    std::atomic<unsigned long> anyChanges_{0};
};

}  // namespace umbra
