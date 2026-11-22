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

#ifndef ANDROID_VENDOR_6XYUN_ENCODER_USAGE_OVERRIDE_H
#define ANDROID_VENDOR_6XYUN_ENCODER_USAGE_OVERRIDE_H

#include <memory>
#include <string>

#include <C2ComponentFactory.h>
#include <util/C2InterfaceHelper.h>

namespace android {

// 等价于 V4L2ComponentFactory::create()，但返回的工厂会把输入面 usage
// 补上 CPU_READ。
std::unique_ptr<C2ComponentFactory> CreateV4L2EncoderFactoryWithCpuReadableInput(
        const std::string& componentName, std::shared_ptr<C2ReflectorHelper> reflector);

}  // namespace android

#endif  // ANDROID_VENDOR_6XYUN_ENCODER_USAGE_OVERRIDE_H
