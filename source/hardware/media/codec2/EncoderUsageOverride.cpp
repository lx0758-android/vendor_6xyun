// OrangePi-3B (RK3566) Codec2 编码器的输入面 usage 修正
//
// external/v4l2_codec2 的 EncodeInterface 把输入面 usage 声明为
// BufferUsage::VIDEO_ENCODER（即 C2MemoryUsage::HW_VIDEO_ENCODER），但
// EncodeComponent 自己在 CPU 上映射输入图（getVideoFrameLayout() 里的
// block.map()）。CCodec 会把这个声明直接转成 surface 的 gralloc usage，
// minigbm 因此拒绝 lock()，编码第一帧就返回 C2_CORRUPTED。
//
// 这里在 vendor 侧包一层 C2Component/C2ComponentInterface，只在查询
// C2_PARAMKEY_INPUT_STREAM_USAGE 时补上 CPU_READ，不改动上游代码。

#include "EncoderUsageOverride.h"

#include <list>
#include <memory>
#include <string>
#include <vector>

#include <C2Component.h>
#include <C2Config.h>
#include <log/log.h>
#include <util/C2InterfaceHelper.h>
#include <v4l2_codec2/v4l2/V4L2ComponentFactory.h>

namespace android {

namespace {

// 只在输入流的 usage 上补 CPU_READ，其他参数原样返回。
void AddCpuReadToInputUsage(C2Param& param) {
    auto* usage = C2StreamUsageTuning::input::From(&param);
    if (usage != nullptr) {
        usage->value |= static_cast<uint64_t>(C2MemoryUsage::CPU_READ);
    }
}

class CpuReadableInputInterface : public C2ComponentInterface {
public:
    explicit CpuReadableInputInterface(std::shared_ptr<C2ComponentInterface> impl)
          : mImpl(std::move(impl)) {}

    C2String getName() const override { return mImpl->getName(); }

    c2_node_id_t getId() const override { return mImpl->getId(); }

    c2_status_t query_vb(const std::vector<C2Param*>& stackParams,
                         const std::vector<C2Param::Index>& heapParamIndices,
                         c2_blocking_t mayBlock,
                         std::vector<std::unique_ptr<C2Param>>* const heapParams) const override {
        c2_status_t res = mImpl->query_vb(stackParams, heapParamIndices, mayBlock, heapParams);
        for (C2Param* param : stackParams) {
            if (param != nullptr) AddCpuReadToInputUsage(*param);
        }
        if (heapParams != nullptr) {
            for (const std::unique_ptr<C2Param>& param : *heapParams) {
                if (param != nullptr) AddCpuReadToInputUsage(*param);
            }
        }
        return res;
    }

    c2_status_t config_vb(const std::vector<C2Param*>& params, c2_blocking_t mayBlock,
                          std::vector<std::unique_ptr<C2SettingResult>>* const failures) override {
        return mImpl->config_vb(params, mayBlock, failures);
    }

    c2_status_t createTunnel_sm(c2_node_id_t targetComponent) override {
        return mImpl->createTunnel_sm(targetComponent);
    }

    c2_status_t releaseTunnel_sm(c2_node_id_t targetComponent) override {
        return mImpl->releaseTunnel_sm(targetComponent);
    }

    c2_status_t querySupportedParams_nb(
            std::vector<std::shared_ptr<C2ParamDescriptor>>* const params) const override {
        return mImpl->querySupportedParams_nb(params);
    }

    c2_status_t querySupportedValues_vb(std::vector<C2FieldSupportedValuesQuery>& fields,
                                        c2_blocking_t mayBlock) const override {
        return mImpl->querySupportedValues_vb(fields, mayBlock);
    }

private:
    std::shared_ptr<C2ComponentInterface> mImpl;
};

// 透明组件包装：所有调用原样转发，只通过 Interface 修正输入 usage。
class CpuReadableInputComponent : public C2Component {
public:
    CpuReadableInputComponent(std::shared_ptr<C2Component> impl,
                              std::shared_ptr<C2ComponentInterface> intf)
          : mImpl(std::move(impl)), mInterface(std::move(intf)) {}

    ~CpuReadableInputComponent() override = default;

    c2_status_t setListener_vb(const std::shared_ptr<Listener>& listener,
                               c2_blocking_t mayBlock) override {
        return mImpl->setListener_vb(listener, mayBlock);
    }

    c2_status_t queue_nb(std::list<std::unique_ptr<C2Work>>* const items) override {
        return mImpl->queue_nb(items);
    }

    c2_status_t announce_nb(const std::vector<C2WorkOutline>& items) override {
        return mImpl->announce_nb(items);
    }

    c2_status_t flush_sm(flush_mode_t mode,
                         std::list<std::unique_ptr<C2Work>>* const flushedWork) override {
        return mImpl->flush_sm(mode, flushedWork);
    }

    c2_status_t drain_nb(drain_mode_t mode) override { return mImpl->drain_nb(mode); }

    c2_status_t start() override { return mImpl->start(); }

    c2_status_t stop() override { return mImpl->stop(); }

    c2_status_t reset() override { return mImpl->reset(); }

    c2_status_t release() override { return mImpl->release(); }

    std::shared_ptr<C2ComponentInterface> intf() override { return mInterface; }

private:
    std::shared_ptr<C2Component> mImpl;
    std::shared_ptr<C2ComponentInterface> mInterface;
};

class CpuReadableInputFactory : public C2ComponentFactory {
public:
    explicit CpuReadableInputFactory(std::unique_ptr<C2ComponentFactory> impl)
          : mImpl(std::move(impl)) {}

    c2_status_t createComponent(c2_node_id_t id, std::shared_ptr<C2Component>* const component,
                                ComponentDeleter deleter) override {
        std::shared_ptr<C2Component> impl;
        c2_status_t res = mImpl->createComponent(id, &impl, deleter);
        if (res != C2_OK || !impl) return res != C2_OK ? res : C2_NO_MEMORY;

        std::shared_ptr<C2ComponentInterface> intf = impl->intf();
        if (!intf) {
            ALOGE("component returned a null interface");
            return C2_CORRUPTED;
        }
        *component = std::make_shared<CpuReadableInputComponent>(
                std::move(impl), std::make_shared<CpuReadableInputInterface>(std::move(intf)));
        return C2_OK;
    }

    c2_status_t createInterface(c2_node_id_t id,
                                std::shared_ptr<C2ComponentInterface>* const interface,
                                InterfaceDeleter deleter) override {
        std::shared_ptr<C2ComponentInterface> impl;
        c2_status_t res = mImpl->createInterface(id, &impl, deleter);
        if (res != C2_OK || !impl) return res != C2_OK ? res : C2_NO_MEMORY;
        *interface = std::make_shared<CpuReadableInputInterface>(std::move(impl));
        return C2_OK;
    }

private:
    std::unique_ptr<C2ComponentFactory> mImpl;
};

}  // namespace

std::unique_ptr<C2ComponentFactory> CreateV4L2EncoderFactoryWithCpuReadableInput(
        const std::string& componentName, std::shared_ptr<C2ReflectorHelper> reflector) {
    std::unique_ptr<V4L2ComponentFactory> impl =
            V4L2ComponentFactory::create(componentName, std::move(reflector));
    if (impl == nullptr) {
        ALOGE("failed to create V4L2 component factory for %s", componentName.c_str());
        return nullptr;
    }
    return std::make_unique<CpuReadableInputFactory>(std::move(impl));
}

}  // namespace android
