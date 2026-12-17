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

namespace umbra {

// Wherever an AudioControls' effective gain actually gets applied — on
// Windows, VideoEngine's WASAPI stream (IAudioStreamVolume, so the change
// is heard immediately instead of after whatever's already buffered);
// in tests, a gmock mock (audio_controls_test.cpp).
class IAudioGainSink {
   public:
    virtual ~IAudioGainSink() = default;
    // linearGain is already clamped to [0, 1] and already reflects mute.
    virtual void setGain(float linearGain) = 0;
};

// VideoEngine's setVolume()/setMuted() control surface (#119), split out
// so the state handling — clamping, mute remembering the volume it
// silenced, only touching the sink when the effective gain actually
// changes — is unit-testable without a live audio device.
class AudioControls {
   public:
    // Pushes the initial gain (1.0, unmuted) into sink right away, so the
    // sink never runs with some leftover value of its own.
    explicit AudioControls(IAudioGainSink& sink);

    // linear is clamped to [0, 1]; NaN is ignored.
    void setVolume(float linear);
    void setMuted(bool muted);

    float volume() const { return volume_; }
    bool muted() const { return muted_; }
    float effectiveGain() const { return muted_ ? 0.0f : volume_; }

    // Re-sends the current gain — for when the sink itself was recreated
    // (e.g. VideoEngine reopening its audio stream on a new default
    // output device) and lost what it had been set to.
    void reapply();

   private:
    void push();

    IAudioGainSink& sink_;
    float volume_ = 1.0f;
    bool muted_ = false;
    float lastPushed_ = -1.0f;
};

// Maps WallpaperProfile::volume's 0-100 slider percentage onto the linear
// gain setVolume() takes. Squared rather than proportional: loudness is
// perceived roughly logarithmically, and a straight percentage puts
// nearly all of the audible change in the bottom fifth of the slider.
float volumePercentToLinearGain(int percent);

}  // namespace umbra
