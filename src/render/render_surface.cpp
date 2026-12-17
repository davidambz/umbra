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

#include "render/render_surface.h"

#include <d3d11_4.h>
#include <dxgi.h>

#include <stdexcept>

namespace umbra {

namespace {

Microsoft::WRL::ComPtr<IDXGISwapChain> createSwapChain(HWND window, int width, int height,
                                                       ID3D11Device* device) {
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Width = static_cast<UINT>(width);
    desc.BufferDesc.Height = static_cast<UINT>(height);
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgiDevice)))) {
        throw std::runtime_error("failed to query IDXGIDevice from D3D11 device");
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter))) {
        throw std::runtime_error("failed to get IDXGIAdapter from IDXGIDevice");
    }
    Microsoft::WRL::ComPtr<IDXGIFactory> factory;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
        throw std::runtime_error("failed to get IDXGIFactory from IDXGIAdapter");
    }

    Microsoft::WRL::ComPtr<IDXGISwapChain> swapChain;
    if (FAILED(factory->CreateSwapChain(device, &desc, &swapChain))) {
        throw std::runtime_error("failed to create DXGI swap chain");
    }
    return swapChain;
}

}  // namespace

RenderSurface::RenderSurface(HWND window, int width, int height) : width_(width), height_(height) {
    const D3D_FEATURE_LEVEL featureLevels[] = {D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL selectedLevel{};

    // VIDEO_SUPPORT lets VideoEngine hand this device to Media Foundation
    // so decoding and color conversion run on the GPU (see
    // VideoEngine::openSource) instead of costing ~20ms of CPU per 1080p
    // frame on the render thread. Dropped again below if a driver refuses
    // it — VideoEngine then falls back to decoding on the CPU.
    UINT deviceFlags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
#ifndef NDEBUG
    deviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    HRESULT hr =
        D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, deviceFlags, featureLevels, 1,
                          D3D11_SDK_VERSION, &device_, &selectedLevel, &context_);
    if (FAILED(hr) && (deviceFlags & D3D11_CREATE_DEVICE_VIDEO_SUPPORT)) {
        deviceFlags &= ~D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, deviceFlags,
                               featureLevels, 1, D3D11_SDK_VERSION, &device_, &selectedLevel,
                               &context_);
    }
    if (FAILED(hr) && (deviceFlags & D3D11_CREATE_DEVICE_DEBUG)) {
        // The D3D11 debug layer requires the optional "Graphics Tools"
        // Windows feature; fall back to a non-debug device rather than
        // failing every debug build on a machine that lacks it.
        deviceFlags &= ~D3D11_CREATE_DEVICE_DEBUG;
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, deviceFlags,
                               featureLevels, 1, D3D11_SDK_VERSION, &device_, &selectedLevel,
                               &context_);
    }
    if (FAILED(hr)) {
        throw std::runtime_error("failed to create Direct3D 11 device");
    }
    // Media Foundation's decoder uses this device from its own worker
    // threads once VideoEngine shares it; without multithread protection
    // that races the render thread's own use of the immediate context.
    Microsoft::WRL::ComPtr<ID3D11Multithread> multithread;
    if (SUCCEEDED(device_.As(&multithread))) {
        multithread->SetMultithreadProtected(TRUE);
    }

    swapChain_ = createSwapChain(window, width, height, device_.Get());
    createBackBufferView();
}

void RenderSurface::createBackBufferView() {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) {
        throw std::runtime_error("failed to get swap chain back buffer");
    }
    if (FAILED(device_->CreateRenderTargetView(backBuffer.Get(), nullptr, &backBufferView_))) {
        throw std::runtime_error("failed to create back buffer render target view");
    }
}

bool RenderSurface::present() {
    const HRESULT hr = swapChain_->Present(1, 0);
    return hr != DXGI_ERROR_DEVICE_REMOVED && hr != DXGI_ERROR_DEVICE_RESET;
}

}  // namespace umbra
