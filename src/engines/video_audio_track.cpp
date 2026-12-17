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

#include "engines/video_audio_track.h"

#include <mfapi.h>
#include <mferror.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace umbra {

namespace {

constexpr double kHundredNanosecondsPerSecond = 10'000'000.0;
// A gap between where the decoded audio has reached and the next
// sample's timestamp bigger than this is filled with silence rather than
// closed up, so audio after the gap still lands where it belongs.
constexpr double kGapToleranceSeconds = 0.005;
// Silence for a gap is padded at most this much per feedSource() call, so
// a long gap is spread across pumps rather than processed all at once.
constexpr double kMaxSilencePadSeconds = 2.0;

}  // namespace

VideoAudioTrack::VideoAudioTrack(const std::wstring& path, double clipDurationSeconds,
                                 double startTimelineSeconds, double speed, float gain)
    : path_(path), clipDurationSeconds_(clipDurationSeconds), gain_(gain) {
    if (clipDurationSeconds_ <= 0.0) {
        // Without a known duration there's no loop length to keep audio
        // aligned to — VideoEngine doesn't ask for audio in that case.
        throw std::runtime_error("audio needs a known clip duration");
    }
    openReader(path);
    openDevice();

    stretcher_.emplace(sampleRate_, channels_);
    stretcher_->setSpeed(speed);

    const double start = std::max(0.0, startTimelineSeconds);
    loopIndex_ = static_cast<long long>(std::floor(start / clipDurationSeconds_));
    baseFrame_ = std::llround(start * sampleRate_);
    const double local = start - static_cast<double>(loopIndex_) * clipDurationSeconds_;
    if (local > 0.0 && !seekReaderTo(local)) {
        throw std::runtime_error("failed to seek audio stream");
    }
    setGain(gain_);
}

VideoAudioTrack::~VideoAudioTrack() {
    if (client_ != nullptr && started_) {
        client_->Stop();
    }
}

void VideoAudioTrack::openReader(const std::wstring& path) {
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader_))) {
        throw std::runtime_error("failed to open audio stream");
    }
    // Only the audio stream is read here; leaving the video stream
    // selected would make the reader queue up decoded video nobody reads.
    reader_->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(reader_->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE))) {
        throw NoAudioStreamError("video file has no audio stream");
    }

    // Only the sample format is pinned: the decoder keeps the stream's own
    // sample rate and channel layout, and WASAPI's AUTOCONVERTPCM below
    // converts that to whatever the device mixes at.
    Microsoft::WRL::ComPtr<IMFMediaType> requested;
    if (FAILED(MFCreateMediaType(&requested)) ||
        FAILED(requested->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
        FAILED(requested->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float)) ||
        FAILED(reader_->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr,
                                            requested.Get()))) {
        throw std::runtime_error("audio stream can't be decoded to float PCM");
    }

    Microsoft::WRL::ComPtr<IMFMediaType> current;
    UINT32 rate = 0;
    UINT32 channels = 0;
    if (FAILED(reader_->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &current)) ||
        FAILED(current->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) ||
        FAILED(current->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) || rate == 0 ||
        channels == 0) {
        throw std::runtime_error("failed to read audio stream format");
    }
    sampleRate_ = static_cast<int>(rate);
    channels_ = static_cast<int>(channels);
}

void VideoAudioTrack::openDevice() {
    Microsoft::WRL::ComPtr<IMFMediaType> current;
    if (FAILED(reader_->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &current))) {
        throw std::runtime_error("failed to read audio stream format");
    }
    WAVEFORMATEX* format = nullptr;
    UINT32 formatSize = 0;
    if (FAILED(MFCreateWaveFormatExFromMFMediaType(current.Get(), &format, &formatSize,
                                                   MFWaveFormatExConvertFlag_ForceExtensible))) {
        throw std::runtime_error("failed to build audio output format");
    }

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    Microsoft::WRL::ComPtr<IMMDevice> device;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  IID_PPV_ARGS(&enumerator));
    if (SUCCEEDED(hr)) {
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    }
    if (SUCCEEDED(hr)) {
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client_);
    }
    if (SUCCEEDED(hr)) {
        // A one-second device buffer, kept about half full by pump(): deep
        // enough that even a heavily throttled render loop (Battery
        // Saver's reduced fps cap) calls pump() long before it runs dry.
        constexpr REFERENCE_TIME kBufferDuration = 10'000'000;
        hr = client_->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
            kBufferDuration, 0, format, nullptr);
    }
    CoTaskMemFree(format);
    if (SUCCEEDED(hr)) {
        hr = client_->GetBufferSize(&bufferFrames_);
    }
    if (SUCCEEDED(hr)) {
        hr = client_->GetService(IID_PPV_ARGS(&renderClient_));
    }
    if (SUCCEEDED(hr)) {
        hr = client_->GetService(IID_PPV_ARGS(&streamVolume_));
    }
    if (FAILED(hr)) {
        throw std::runtime_error("failed to open the default audio output device");
    }
}

bool VideoAudioTrack::seekReaderTo(double localSeconds) {
    PROPVARIANT position;
    PropVariantInit(&position);
    InitPropVariantFromInt64(std::llround(localSeconds * kHundredNanosecondsPerSecond), &position);
    const HRESULT hr = reader_->SetCurrentPosition(GUID_NULL, position);
    PropVariantClear(&position);
    return SUCCEEDED(hr);
}

long long VideoAudioTrack::absoluteFramesFed() const {
    return baseFrame_ + static_cast<long long>(stretcher_->inputFramesPushed());
}

long long VideoAudioTrack::loopEndFrame() const {
    // Rounded from the exact boundary every loop, not accumulated per
    // loop, so the rounding doesn't add up into drift over hours.
    return std::llround(static_cast<double>(loopIndex_ + 1) * clipDurationSeconds_ * sampleRate_);
}

void VideoAudioTrack::finishLoop() {
    // Padding out to the loop boundary happens in feedSource(), a bounded
    // step per call, so a short audio track in a long clip doesn't make
    // one pump() stretch a minute of silence.
    paddingToLoopEnd_ = true;
}

bool VideoAudioTrack::padTowardLoopEnd() {
    const long long remaining = loopEndFrame() - absoluteFramesFed();
    const long long step = std::llround(kMaxSilencePadSeconds * sampleRate_);
    if (remaining > 0) {
        stretcher_->pushSilence(static_cast<size_t>(std::min(remaining, step)));
    }
    if (absoluteFramesFed() < loopEndFrame()) {
        return true;
    }
    paddingToLoopEnd_ = false;
    ++loopIndex_;
    rewindReader();
    return true;
}

void VideoAudioTrack::rewindReader() {
    // A fresh reader rather than SetCurrentPosition(0) on the one that
    // just hit end of stream: on a synchronous source reader that
    // seek-after-EOS occasionally leaves the next ReadSample() blocked
    // forever (reproduced in a stress test: every hang was at the loop
    // point), and ReadSample() runs on the render thread — one such hang
    // froze every monitor for good. Opening a reader costs a few ms once
    // per loop; a wedged render thread is unrecoverable.
    reader_.Reset();
    try {
        openReader(path_);
    } catch (const std::exception&) {
        failed_ = true;  // VideoEngine reopens the whole track later
    }
}

bool VideoAudioTrack::feedSource() {
    if (paddingToLoopEnd_) {
        return padTowardLoopEnd();
    }
    if (heldSample_ == nullptr) {
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        Microsoft::WRL::ComPtr<IMFSample> sample;
        const HRESULT hr = reader_->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr,
                                               &flags, &timestamp, &sample);
        if (FAILED(hr)) {
            if (++consecutiveReadFailures_ >= kMaxConsecutiveReadFailures) {
                failed_ = true;
            }
            return false;
        }
        consecutiveReadFailures_ = 0;

        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            finishLoop();
            return true;
        }
        if (sample == nullptr) {
            return true;  // a stream tick/gap notification, nothing to decode
        }
        heldSample_ = std::move(sample);
        heldTimestamp_ = timestamp;
    }

    const double loopStartSeconds = static_cast<double>(loopIndex_) * clipDurationSeconds_;
    const long long sampleStart = std::llround(
        (loopStartSeconds + static_cast<double>(heldTimestamp_) / kHundredNanosecondsPerSecond) *
        sampleRate_);
    const long long loopEnd = loopEndFrame();

    if (sampleStart > absoluteFramesFed() + std::llround(kGapToleranceSeconds * sampleRate_)) {
        // A gap before this sample (a stream starting late, or a hole in
        // it): pad silence up to its timestamp so it plays where it
        // belongs. Padded in bounded steps across calls — the sample stays
        // held until the gap is closed — so a long gap neither stalls one
        // pump() nor gets cut short and shifts everything after it early.
        const long long gap = std::min(sampleStart, loopEnd) - absoluteFramesFed();
        const long long step = std::llround(kMaxSilencePadSeconds * sampleRate_);
        if (gap > 0) {
            stretcher_->pushSilence(static_cast<size_t>(std::min(gap, step)));
        }
        if (absoluteFramesFed() >= loopEnd) {
            // The sample starts past the clip's duration — it belongs to
            // nothing this loop plays.
            heldSample_.Reset();
            finishLoop();
        }
        return true;
    }

    Microsoft::WRL::ComPtr<IMFSample> sample = std::move(heldSample_);
    Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) {
        return true;
    }
    BYTE* data = nullptr;
    DWORD length = 0;
    if (FAILED(buffer->Lock(&data, nullptr, &length))) {
        return true;
    }

    const size_t frameBytes = sizeof(float) * static_cast<size_t>(channels_);
    size_t frames = length / frameBytes;
    const float* samples = reinterpret_cast<const float*>(data);

    const long long fed = absoluteFramesFed();
    if (sampleStart < fed) {
        // Overlaps audio already fed — typically right after a seek, which
        // lands on the keyframe before the requested position.
        const size_t skip = static_cast<size_t>(
            std::min<long long>(fed - sampleStart, static_cast<long long>(frames)));
        samples += skip * static_cast<size_t>(channels_);
        frames -= skip;
    }

    const long long room = loopEnd - absoluteFramesFed();
    const size_t take =
        static_cast<size_t>(std::clamp<long long>(room, 0, static_cast<long long>(frames)));
    if (take > 0) {
        stretcher_->push(samples, take);
    }
    buffer->Unlock();

    if (absoluteFramesFed() >= loopEnd) {
        // The audio stream runs past the clip's duration — drop the rest
        // of it so the next loop starts exactly where video's does.
        finishLoop();
    }
    return true;
}

void VideoAudioTrack::pump() {
    if (failed_ || paused_) {
        return;
    }

    UINT32 padding = 0;
    if (FAILED(client_->GetCurrentPadding(&padding))) {
        // AUDCLNT_E_DEVICE_INVALIDATED and friends: the device went away.
        failed_ = true;
        return;
    }

    const UINT32 target =
        std::min<UINT32>(bufferFrames_, static_cast<UINT32>(kTargetBufferSeconds * sampleRate_));
    if (padding < target) {
        const UINT32 wanted = target - padding;
        scratch_.resize(static_cast<size_t>(wanted) * channels_);
        size_t ready = stretcher_->pull(scratch_.data(), wanted);
        // Bounded so a decoder that keeps returning empty samples can't
        // spin here forever.
        for (int attempts = 0; ready < wanted && !failed_ && attempts < 256; ++attempts) {
            if (!feedSource()) {
                break;
            }
            ready += stretcher_->pull(scratch_.data() + ready * channels_, wanted - ready);
        }

        if (ready > 0) {
            BYTE* destination = nullptr;
            if (FAILED(renderClient_->GetBuffer(static_cast<UINT32>(ready), &destination))) {
                failed_ = true;
                return;
            }
            std::memcpy(destination, scratch_.data(), ready * sizeof(float) * channels_);
            renderClient_->ReleaseBuffer(static_cast<UINT32>(ready), 0);
        }
    }

    if (!started_) {
        if (FAILED(client_->Start())) {
            failed_ = true;
            return;
        }
        started_ = true;
    }
}

void VideoAudioTrack::setPaused(bool paused) {
    if (paused == paused_) {
        return;
    }
    paused_ = paused;
    if (client_ == nullptr || !started_) {
        return;
    }
    if (paused_) {
        // Stop() keeps whatever's queued, so resuming picks up exactly
        // where it left off — and audibleTimelineSeconds() stays frozen
        // in the meantime, holding video on the same frame.
        client_->Stop();
    } else if (FAILED(client_->Start())) {
        failed_ = true;
    }
}

void VideoAudioTrack::setSpeed(double speed) { stretcher_->setSpeed(speed); }

void VideoAudioTrack::setGain(float linearGain) {
    gain_ = linearGain;
    if (streamVolume_ == nullptr) {
        return;
    }
    std::vector<float> volumes(static_cast<size_t>(channels_), gain_);
    streamVolume_->SetAllVolumes(static_cast<UINT32>(channels_), volumes.data());
}

std::optional<double> VideoAudioTrack::audibleTimelineSeconds() const {
    if (!started_ || failed_) {
        return std::nullopt;
    }
    UINT32 padding = 0;
    if (FAILED(client_->GetCurrentPadding(&padding))) {
        return std::nullopt;
    }
    // stretcher_'s source position is where the next frame pulled out of
    // it comes from; everything still sitting in the device buffer
    // (padding frames, at roughly the current speed) hasn't been heard
    // yet, so step back by that much.
    const double sourceFrames =
        stretcher_->sourcePositionFrames() - static_cast<double>(padding) * stretcher_->speed();
    return std::max(0.0, (static_cast<double>(baseFrame_) + sourceFrames) / sampleRate_);
}

}  // namespace umbra
