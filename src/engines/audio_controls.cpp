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

#include "engines/audio_controls.h"

#include <algorithm>
#include <cmath>

namespace umbra {

AudioControls::AudioControls(IAudioGainSink& sink) : sink_(sink) { push(); }

void AudioControls::setVolume(float linear) {
    if (std::isnan(linear)) {
        return;
    }
    volume_ = std::clamp(linear, 0.0f, 1.0f);
    push();
}

void AudioControls::setMuted(bool muted) {
    muted_ = muted;
    push();
}

void AudioControls::reapply() {
    lastPushed_ = -1.0f;
    push();
}

void AudioControls::push() {
    const float gain = effectiveGain();
    if (gain == lastPushed_) {
        return;
    }
    lastPushed_ = gain;
    sink_.setGain(gain);
}

float volumePercentToLinearGain(int percent) {
    const float fraction = static_cast<float>(std::clamp(percent, 0, 100)) / 100.0f;
    return fraction * fraction;
}

}  // namespace umbra
