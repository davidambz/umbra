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

#include "engines/video_engine.h"

#include <d3d11_4.h>
#include <mfapi.h>
#include <mferror.h>
#include <propvarutil.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "engines/win32_text.h"

namespace umbra {

namespace {

// Media Foundation's startup/shutdown is process-wide and ref-counted here
// so that having several VideoEngine instances alive at once (one per
// monitor, per ARCHITECTURE.md) doesn't tear it down out from under a
// sibling instance.
std::atomic<int> g_mfRefCount{0};

void acquireMediaFoundation() {
    if (g_mfRefCount.fetch_add(1) == 0) {
        if (FAILED(MFStartup(MF_VERSION))) {
            g_mfRefCount.store(0);
            throw std::runtime_error("failed to start Media Foundation");
        }
    }
}

void releaseMediaFoundation() {
    if (g_mfRefCount.fetch_sub(1) == 1) {
        MFShutdown();
    }
}

}  // namespace

VideoEngine::VideoEngine(ID3D11Device* device, const std::string& path, int fpsCap,
                         bool enableAudio)
    : device_(device), widePath_(utf8ToWide(path)), clock_(0.0, fpsCap) {
    device_->GetImmediateContext(&context_);
    acquireMediaFoundation();
    try {
        openSource(path, fpsCap);
        createTexture();
    } catch (...) {
        releaseMediaFoundation();
        throw;
    }
    audioWanted_ = enableAudio && durationSeconds_ > 0.0;
    tryOpenAudio();
}

VideoEngine::~VideoEngine() {
    // Before Media Foundation is released below — the audio track owns a
    // source reader of its own.
    audio_.reset();
    pendingSample_.Reset();
    reader_.Reset();
    deviceManager_.Reset();
    releaseMediaFoundation();
}

bool VideoEngine::openGpuReader() {
    // Only a device created with D3D11_CREATE_DEVICE_VIDEO_SUPPORT exposes
    // ID3D11VideoDevice; sharing any other device with Media Foundation
    // was seen to deadlock the first ReadSample() rather than fail.
    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice;
    if (FAILED(device_.As(&videoDevice))) {
        return false;
    }
    // Media Foundation drives this device from its own worker threads;
    // without multithread protection that races (and can deadlock
    // against) the render thread's immediate-context use. RenderSurface
    // already turns it on — set here too so VideoEngine doesn't silently
    // depend on how its caller created the device.
    Microsoft::WRL::ComPtr<ID3D11Multithread> multithread;
    if (FAILED(device_.As(&multithread))) {
        return false;
    }
    multithread->SetMultithreadProtected(TRUE);

    UINT resetToken = 0;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> manager;
    Microsoft::WRL::ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateDXGIDeviceManager(&resetToken, &manager)) ||
        FAILED(manager->ResetDevice(device_.Get(), resetToken)) ||
        FAILED(MFCreateAttributes(&attributes, 2)) ||
        FAILED(attributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, manager.Get())) ||
        // The GPU counterpart of MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING
        // below: lets the reader insert a D3D11 video processor to turn
        // the decoder's NV12 into the BGRA the compositor samples.
        FAILED(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE))) {
        return false;
    }

    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(widePath_.c_str(), attributes.Get(), &reader))) {
        return false;
    }
    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);

    // ARGB32, not RGB32: decoded frames are copied texture-to-texture, and
    // ARGB32 is DXGI_FORMAT_B8G8R8A8_UNORM, the same format as texture_
    // (RGB32's B8G8R8X8 isn't copy-compatible with it).
    Microsoft::WRL::ComPtr<IMFMediaType> outputType;
    if (FAILED(MFCreateMediaType(&outputType)) ||
        FAILED(outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_ARGB32)) ||
        FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr,
                                           outputType.Get())) ||
        FAILED(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE))) {
        return false;
    }

    reader_ = std::move(reader);
    deviceManager_ = std::move(manager);
    gpuDecode_ = true;
    return true;
}

void VideoEngine::openCpuReader(const std::string& path) {
    Microsoft::WRL::ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 2)) ||
        FAILED(attributes->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, FALSE)) ||
        // With hardware (DXVA) decode enabled above, the decoder MFT
        // typically only produces NV12 — requesting RGB32 directly from
        // SetCurrentMediaType() below then fails with
        // MF_E_INVALIDMEDIATYPE unless the source reader is allowed to
        // insert a video processor MFT to bridge NV12 -> RGB32 itself.
        FAILED(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) ||
        FAILED(MFCreateSourceReaderFromURL(widePath_.c_str(), attributes.Get(), &reader_))) {
        throw std::runtime_error("failed to open video file: " + path);
    }

    // Only the video stream is read from this reader (audio has its own,
    // see VideoAudioTrack) — left selected, the audio stream would be
    // decoded and queued up inside this reader with nothing ever reading
    // it.
    reader_->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);

    // Decode to RGB32 (byte order B,G,R,A — matches DXGI_FORMAT_B8G8R8A8_UNORM)
    // so the decoded buffer can be uploaded straight into a D3D11 texture
    // with no additional color conversion.
    Microsoft::WRL::ComPtr<IMFMediaType> outputType;
    if (FAILED(MFCreateMediaType(&outputType)) ||
        FAILED(outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) ||
        FAILED(reader_->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr,
                                            outputType.Get())) ||
        FAILED(reader_->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE))) {
        throw std::runtime_error("video file has no usable video stream: " + path);
    }
}

void VideoEngine::openSource(const std::string& path, int fpsCap) {
    // GPU decoding first: copying a 1080p frame through system memory and
    // converting it on the CPU costs ~20ms per frame — too slow to keep a
    // 60fps clip in real time, let alone one per monitor on one thread.
    // Falls back to the CPU path wherever the device/driver can't do it.
    if (!openGpuReader()) {
        openCpuReader(path);
    }

    Microsoft::WRL::ComPtr<IMFMediaType> currentType;
    UINT32 width = 0;
    UINT32 height = 0;
    if (FAILED(reader_->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &currentType)) ||
        FAILED(MFGetAttributeSize(currentType.Get(), MF_MT_FRAME_SIZE, &width, &height))) {
        throw std::runtime_error("failed to read video frame size: " + path);
    }
    frameSize_ = Size{static_cast<int>(width), static_cast<int>(height)};

    UINT32 rateNumerator = 0;
    UINT32 rateDenominator = 0;
    if (SUCCEEDED(MFGetAttributeRatio(currentType.Get(), MF_MT_FRAME_RATE, &rateNumerator,
                                      &rateDenominator)) &&
        rateNumerator > 0 && rateDenominator > 0) {
        frameRate_ = static_cast<double>(rateNumerator) / rateDenominator;
    }

    PROPVARIANT durationVar;
    PropVariantInit(&durationVar);
    double durationSeconds = 0.0;
    if (SUCCEEDED(reader_->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION,
                                                    &durationVar))) {
        UINT64 durationTicks = 0;
        if (SUCCEEDED(PropVariantToUInt64(durationVar, &durationTicks))) {
            // MF_PD_DURATION is in 100-nanosecond units.
            durationSeconds = static_cast<double>(durationTicks) / 10'000'000.0;
        }
    }
    PropVariantClear(&durationVar);

    durationSeconds_ = durationSeconds;
    clock_ = PlaybackClock(durationSeconds, fpsCap);
}

void VideoEngine::createTexture() {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(frameSize_.width);
    desc.Height = static_cast<UINT>(frameSize_.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    // GPU decode copies frames texture-to-texture (DEFAULT usage); the CPU
    // fallback maps and writes them (DYNAMIC + CPU write).
    desc.Usage = gpuDecode_ ? D3D11_USAGE_DEFAULT : D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = gpuDecode_ ? 0 : D3D11_CPU_ACCESS_WRITE;

    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture_)) ||
        FAILED(device_->CreateShaderResourceView(texture_.Get(), nullptr, &frameView_))) {
        throw std::runtime_error("failed to create video frame texture");
    }
}

void VideoEngine::tryOpenAudio() {
    if (!audioWanted_ || audio_ != nullptr) {
        return;
    }
    try {
        // Picks up from wherever video currently is, so reopening after a
        // device change doesn't restart the soundtrack from the top.
        audio_ = std::make_unique<VideoAudioTrack>(widePath_, durationSeconds_,
                                                   clock_.timelineSeconds(), clock_.speed(), gain_);
        audio_->setPaused(paused_);
    } catch (const NoAudioStreamError&) {
        audioWanted_ = false;  // a silent clip — nothing to ever retry
    } catch (const std::exception&) {
        // No output device right now, or a WASAPI hiccup — try again
        // later rather than giving up on sound for the whole session, but
        // backing off: each attempt opens a source reader and activates a
        // device synchronously on the render thread, so a machine that
        // simply has no usable output shouldn't pay that every couple of
        // seconds forever. A device being added or the default changing
        // (AudioDeviceWatcher) resets the backoff and retries right away.
        audioRetryCooldownSeconds_ = audioRetryBackoff_.nextDelaySeconds();
        return;
    }
    audioRetryBackoff_.reset();
}

void VideoEngine::setGain(float linearGain) {
    gain_ = linearGain;
    if (audio_ != nullptr) {
        audio_->setGain(linearGain);
    }
}

void VideoEngine::setSpeed(double speed) {
    clock_.setSpeed(speed);
    if (audio_ != nullptr) {
        audio_->setSpeed(clock_.speed());
    }
}

void VideoEngine::setPaused(bool paused) {
    paused_ = paused;
    if (audio_ != nullptr) {
        audio_->setPaused(paused);
    }
}

void VideoEngine::maintainAudio(double deltaSeconds) {
    if (!audioWanted_) {
        return;
    }
    const AudioDeviceWatcher::Snapshot devices = AudioDeviceWatcher::instance().snapshot();
    if (audio_ != nullptr && devices.defaultChanges != seenDevices_.defaultChanges) {
        // The user picked a different default output — follow it, the same
        // as every other app does, instead of staying on the old one until
        // it happens to fail.
        audio_.reset();
        audioRetryCooldownSeconds_ = 0.0;
    }
    if (audio_ == nullptr && devices.anyChanges != seenDevices_.anyChanges) {
        // A device appeared or changed state: worth retrying now rather
        // than waiting out however long the backoff has grown.
        audioRetryBackoff_.reset();
        audioRetryCooldownSeconds_ = 0.0;
    }
    seenDevices_ = devices;

    if (audio_ != nullptr && audio_->failed()) {
        audio_.reset();
        audioRetryCooldownSeconds_ = audioRetryBackoff_.nextDelaySeconds();
    }
    if (audio_ == nullptr) {
        audioRetryCooldownSeconds_ -= deltaSeconds;
        if (audioRetryCooldownSeconds_ <= 0.0) {
            tryOpenAudio();
        }
    }
}

void VideoEngine::advance(double deltaSeconds) {
    maintainAudio(deltaSeconds);

    // The clock and audio keep running even while video decoding is in
    // its failure cooldown below — the soundtrack is independent of a
    // broken stretch of video and shouldn't drain to silence with it.
    resyncCooldownSeconds_ = std::max(0.0, resyncCooldownSeconds_ - deltaSeconds);
    const bool frameDue = clock_.advance(deltaSeconds);
    if (audio_ != nullptr) {
        audio_->pump();
        if (const auto audible = audio_->audibleTimelineSeconds()) {
            clock_.syncTo(*audible);
        }
    }

    if (consecutiveDecodeFailures_ >= kMaxConsecutiveDecodeFailures) {
        retryCooldownSeconds_ -= deltaSeconds;
        if (retryCooldownSeconds_ > 0.0) {
            return;
        }
        // Cooldown elapsed: give decoding another burst of attempts
        // instead of staying blanked forever over what may have been a
        // transient failure.
        consecutiveDecodeFailures_ = 0;
    }

    if (!frameDue) {
        return;
    }

    if (durationSeconds_ > 0.0) {
        presentFrameForClock();
    } else {
        decodeNextFrameSequential();
    }
}

void VideoEngine::followTimeline(double timelineSeconds) { clock_.syncTo(timelineSeconds); }

void VideoEngine::recordDecodeFailure() {
    if (++consecutiveDecodeFailures_ >= kMaxConsecutiveDecodeFailures) {
        // Persistent decode error (corrupt file, codec failure mid-
        // playback) — stop trying every due frame and signal it via a
        // null frame instead of freezing on the last good one forever.
        // advance() retries after kRetryCooldownSeconds rather than
        // giving up for the rest of the process's lifetime.
        frameView_.Reset();
        retryCooldownSeconds_ = kRetryCooldownSeconds;
    }
}

bool VideoEngine::seekVideoTo(double seconds) {
    PROPVARIANT position;
    PropVariantInit(&position);
    InitPropVariantFromInt64(static_cast<LONGLONG>(seconds * 10'000'000.0), &position);
    const HRESULT hr = reader_->SetCurrentPosition(GUID_NULL, position);
    PropVariantClear(&position);
    return SUCCEEDED(hr);
}

bool VideoEngine::seekToStart() {
    PROPVARIANT position;
    PropVariantInit(&position);
    InitPropVariantFromInt64(0, &position);
    const HRESULT hr = reader_->SetCurrentPosition(GUID_NULL, position);
    PropVariantClear(&position);

    if (FAILED(hr)) {
        // A non-seekable source can't loop back to the start — without
        // this, every subsequent advance() would silently retry the seek
        // forever, wedged on the last good frame with no way out. Route
        // it through the same failure-counting/backoff path as a decode
        // error instead.
        recordDecodeFailure();
        return false;
    }
    return true;
}

int VideoEngine::readBudgetFor(double target) const {
    // Enough reads to cover every source frame that became due since the
    // last presentation — which depends on the clip's frame rate, the
    // playback speed and how far apart (fps cap, late timer ticks) due
    // frames are — plus a little slack, but capped so falling behind
    // degrades into dropped frames rather than one long blocking burst.
    const double mediaSinceLast = std::max(0.0, target - lastTargetSeconds_);
    const int due = static_cast<int>(std::ceil(mediaSinceLast * frameRate_));
    return std::clamp(due + 2, kMinReadsPerAdvance, kMaxReadsPerAdvance);
}

void VideoEngine::presentFrameForClock() {
    if (clock_.loopCount() < videoLoop_) {
        // The clock was pulled back across the loop point onto the audio
        // (video had run slightly ahead) — hold the last frame until the
        // audio wraps too, instead of seeking back to the start of the
        // loop video is already in.
        return;
    }
    if (clock_.loopCount() != videoLoop_) {
        if (!seekToStart()) {
            return;
        }
        videoLoop_ = clock_.loopCount();
        videoEndOfLoop_ = false;
        pendingSample_.Reset();
        lastPresentedSeconds_ = 0.0;
        lastTargetSeconds_ = 0.0;
        catchingUp_ = false;
    }

    const double target = clock_.positionSeconds();
    // Right after a resync seek the reader restarts from the keyframe
    // before target, possibly seconds earlier: give it the full budget
    // until it has caught up, and don't seek again in the meantime.
    const int budget = catchingUp_ ? kMaxReadsPerAdvance : readBudgetFor(target);
    lastTargetSeconds_ = target;

    Microsoft::WRL::ComPtr<IMFSample> latest;
    for (int reads = 0; !videoEndOfLoop_;) {
        if (pendingSample_ == nullptr) {
            if (reads++ >= budget) {
                break;
            }
            DWORD flags = 0;
            LONGLONG timestamp = 0;
            Microsoft::WRL::ComPtr<IMFSample> sample;
            const HRESULT hr = reader_->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr,
                                                   &flags, &timestamp, &sample);
            if (FAILED(hr)) {
                recordDecodeFailure();
                break;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                // Hold the last frame until the clock wraps into the next
                // loop (the audio track may run a little longer than the
                // video stream).
                videoEndOfLoop_ = true;
                break;
            }
            if (sample == nullptr) {
                continue;
            }
            consecutiveDecodeFailures_ = 0;
            pendingSample_ = std::move(sample);
            pendingSampleSeconds_ = static_cast<double>(timestamp) / 10'000'000.0;
        }
        if (pendingSampleSeconds_ > target) {
            catchingUp_ = false;
            break;  // not due yet — keep it for a later advance()
        }
        // Only the newest due frame is uploaded; anything older is just
        // decoded past.
        lastPresentedSeconds_ = pendingSampleSeconds_;
        latest = std::move(pendingSample_);
    }

    if (latest != nullptr) {
        uploadFrame(latest.Get());
    }

    // Still well behind after this advance's read budget: decoding can't
    // keep up in real time. Jump to where the clock is instead of falling
    // further behind the audio on every advance.
    if (!videoEndOfLoop_ && !catchingUp_ && pendingSample_ == nullptr &&
        resyncCooldownSeconds_ <= 0.0 && lastPresentedSeconds_ < target - kResyncThresholdSeconds &&
        seekVideoTo(target)) {
        catchingUp_ = true;
        resyncCooldownSeconds_ = kResyncCooldownSeconds;
    }
}

void VideoEngine::decodeNextFrameSequential() {
    DWORD flags = 0;
    Microsoft::WRL::ComPtr<IMFSample> sample;
    const HRESULT hr = reader_->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags,
                                           nullptr, &sample);
    if (FAILED(hr)) {
        recordDecodeFailure();
        return;
    }

    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
        seekToStart();
        return;
    }

    if (sample) {
        consecutiveDecodeFailures_ = 0;
        uploadFrame(sample.Get());
    }
}

void VideoEngine::uploadSystemMemoryFrame(IMFSample* sample) {
    Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) {
        return;
    }
    BYTE* data = nullptr;
    DWORD length = 0;
    if (FAILED(buffer->Lock(&data, nullptr, &length))) {
        return;
    }
    const UINT stride = static_cast<UINT>(frameSize_.width) * 4;
    if (length >= stride * static_cast<UINT>(frameSize_.height)) {
        context_->UpdateSubresource(texture_.Get(), 0, nullptr, data, stride, 0);
        if (frameView_ == nullptr) {
            device_->CreateShaderResourceView(texture_.Get(), nullptr, &frameView_);
        }
    }
    buffer->Unlock();
}

void VideoEngine::uploadFrame(IMFSample* sample) {
    if (gpuDecode_) {
        Microsoft::WRL::ComPtr<IMFMediaBuffer> gpuBuffer;
        Microsoft::WRL::ComPtr<IMFDXGIBuffer> dxgiBuffer;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> decoded;
        UINT subresource = 0;
        if (FAILED(sample->GetBufferByIndex(0, &gpuBuffer))) {
            return;
        }
        if (FAILED(gpuBuffer.As(&dxgiBuffer))) {
            // Some decoder/driver combinations hand back system-memory
            // samples even with a D3D manager attached. texture_ is
            // DEFAULT usage here (no Map), so upload the bytes instead of
            // silently dropping every frame and leaving the wallpaper
            // blank.
            uploadSystemMemoryFrame(sample);
            return;
        }
        if (FAILED(dxgiBuffer->GetResource(IID_PPV_ARGS(&decoded))) ||
            FAILED(dxgiBuffer->GetSubresourceIndex(&subresource))) {
            return;
        }
        // Boxed to the visible frame: decoder surfaces are often padded
        // (e.g. 1088 rows for a 1080p H.264 stream).
        const D3D11_BOX box{
            0, 0, 0, static_cast<UINT>(frameSize_.width), static_cast<UINT>(frameSize_.height), 1};
        context_->CopySubresourceRegion(texture_.Get(), 0, 0, 0, 0, decoded.Get(), subresource,
                                        &box);
        if (frameView_ == nullptr) {
            device_->CreateShaderResourceView(texture_.Get(), nullptr, &frameView_);
        }
        return;
    }

    Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) {
        return;
    }

    BYTE* data = nullptr;
    DWORD dataLength = 0;
    if (FAILED(buffer->Lock(&data, nullptr, &dataLength))) {
        return;
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context_->Map(texture_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        const UINT srcStride = static_cast<UINT>(frameSize_.width) * 4;
        auto* dst = static_cast<BYTE*>(mapped.pData);
        for (int row = 0; row < frameSize_.height; ++row) {
            std::memcpy(dst + static_cast<size_t>(row) * mapped.RowPitch,
                        data + static_cast<size_t>(row) * srcStride, srcStride);
        }
        context_->Unmap(texture_.Get(), 0);
        if (frameView_ == nullptr) {
            // recordDecodeFailure() blanked the view after a run of
            // failures; decoding has recovered, so bring it back —
            // otherwise the retry would decode frames nobody ever sees.
            device_->CreateShaderResourceView(texture_.Get(), nullptr, &frameView_);
        }
    }

    buffer->Unlock();
}

}  // namespace umbra
