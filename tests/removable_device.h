#pragma once

#include <QLibrary>
#include <d3d11on12.h>
#include <d3d12.h>
#include <memory>
#include <rhi/qrhi.h>

/**
 * @brief A device for Direct3D 11 that can be lost, like after an update of the driver
 *
 * Only Direct3D 12 has a function to remove a device, and only for the own process. So this one draws with
 * Direct3D 12 behind the interface of Direct3D 11.
 */
class RemovableDevice {
   public:
    /** @return `nullptr` if it isn't available */
    static std::unique_ptr<RemovableDevice> create() {
        const auto create12 =
            reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(QLibrary::resolve("d3d12", "D3D12CreateDevice"));
        const auto create11 =
            reinterpret_cast<PFN_D3D11ON12_CREATE_DEVICE>(QLibrary::resolve("d3d11", "D3D11On12CreateDevice"));
        if (!create12 || !create11) return nullptr;
        auto ret = std::make_unique<RemovableDevice>();
        if (FAILED(create12(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&ret->m_device12)))) return nullptr;
        const D3D12_COMMAND_QUEUE_DESC queue{};
        if (FAILED(ret->m_device12->CreateCommandQueue(&queue, IID_PPV_ARGS(&ret->m_queue)))) return nullptr;
        IUnknown *queues[] = {ret->m_queue};
        if (FAILED(create11(
                ret->m_device12, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, queues, 1, 0, &ret->m_device11,
                &ret->m_context, nullptr)))
            return nullptr;
        return ret;
    }

    RemovableDevice() = default;
    RemovableDevice(const RemovableDevice &) = delete;
    RemovableDevice &operator=(const RemovableDevice &) = delete;
    ~RemovableDevice() {
        for (IUnknown *object : std::initializer_list<IUnknown *>{m_context, m_device11, m_queue, m_device12}) {
            if (object) object->Release();
        }
    }

    QRhiD3D11NativeHandles handles() const {
        QRhiD3D11NativeHandles ret;
        ret.dev = m_device11;
        ret.context = m_context;
        return ret;
    }

    /** Everything that uses the device fails from now on */
    void remove() { m_device12->RemoveDevice(); }

    bool isRemoved() const { return FAILED(m_device11->GetDeviceRemovedReason()); }

   private:
    ID3D12Device5 *m_device12 = nullptr;
    ID3D12CommandQueue *m_queue = nullptr;
    ID3D11Device *m_device11 = nullptr;
    ID3D11DeviceContext *m_context = nullptr;
};
