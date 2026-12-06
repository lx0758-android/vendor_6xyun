// OrangePi-3B (RK3566) Codec2 AIDL 服务
//
// 注册 c2.v4l2.avc.encoder 与 c2.v4l2.hevc.encoder 两个组件，
// 由内核 rkvenc（VEPU541）驱动完成编码。

//#define LOG_NDEBUG 0
#define LOG_TAG "media.c2-service-6xyun"

#include <signal.h>

#include <memory>
#include <string>

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <minijail.h>

#include <C2Component.h>
#include <codec2/aidl/ComponentStore.h>

#include <v4l2_codec2/components/ComponentStore.h>
#include <v4l2_codec2/v4l2/V4L2ComponentCommon.h>

#include "EncoderUsageOverride.h"
#include "rkvdec/c2/RkvdecC2Decoder.h"

namespace {

// 与系统策略中的 prebuilt_etc 模块
// android.hardware.media.c2-default-seccomp_policy 对应。
constexpr char kBaseSeccompPolicyPath[] =
        "/vendor/etc/seccomp_policy/android.hardware.media.c2-default-seccomp_policy";
// 编码线程需要 eventfd/timerfd/epoll 等默认策略之外的系统调用，
// 补充内容见 seccomp_policy/android.hardware.media.c2-extended-seccomp_policy。
constexpr char kExtSeccompPolicyPath[] =
        "/vendor/etc/seccomp_policy/android.hardware.media.c2-extended-seccomp_policy";

// 一个阻塞操作不应阻塞其它编码会话。
constexpr int kThreadCount = 8;

constexpr char kStoreName[] = "android.componentStore.v4l2.rkvenc";

}  // namespace

int main(int /* argc */, char** /* argv */) {
    signal(SIGPIPE, SIG_IGN);
    // 调试开关：定位 seccomp 问题时可用 debug.codec2.noseccomp=1 临时关闭。
    // 默认仍启用 seccomp。
    if (!android::base::GetBoolProperty("debug.codec2.noseccomp", false)) {
        android::SetUpMinijail(kBaseSeccompPolicyPath, kExtSeccompPolicyPath);
    } else {
        LOG(WARNING) << "seccomp disabled by debug.codec2.noseccomp";
    }

    ABinderProcess_setThreadPoolMaxThreadCount(kThreadCount);
    ABinderProcess_startThreadPool();

    // 只声明内核实际支持的组件。
    auto builder = ::android::ComponentStore::Builder(kStoreName);
    builder.encoder(::android::V4L2ComponentName::kH264Encoder, ::android::VideoCodec::H264,
                    &::android::CreateV4L2EncoderFactoryWithCpuReadableInput);
    builder.encoder(::android::V4L2ComponentName::kHEVCEncoder, ::android::VideoCodec::HEVC,
                    &::android::CreateV4L2EncoderFactoryWithCpuReadableInput);
    // 解码：主线 stateless V4L2（rkvdec）+ cros-codecs。
    builder.decoder("c2.rkvdec.avc.decoder", ::android::VideoCodec::H264,
                    &::android::CreateRkvdecAvcDecoderFactory);
    builder.decoder("c2.rkvdec.hevc.decoder", ::android::VideoCodec::HEVC,
                    &::android::CreateRkvdecHevcDecoderFactory);
    builder.decoder("c2.rkvdec.hevc.decoder.main10", ::android::VideoCodec::HEVC,
                    &::android::CreateRkvdecHevcMain10DecoderFactory);
    std::shared_ptr<C2ComponentStore> c2Store = std::move(builder).build();
    if (c2Store == nullptr) {
        LOG(FATAL) << "Cannot create the v4l2 Codec2 component store.";
    }

    using ::aidl::android::hardware::media::c2::IComponentStore;
    using ::aidl::android::hardware::media::c2::utils::ComponentStore;

    std::shared_ptr<IComponentStore> store =
            ::ndk::SharedRefBase::make<ComponentStore>(c2Store);
    const std::string serviceName = std::string(IComponentStore::descriptor) + "/default";
    binder_exception_t ex = AServiceManager_addService(
            store->asBinder().get(), serviceName.c_str());
    if (ex != EX_NONE) {
        LOG(FATAL) << "Cannot register Codec2 IComponentStore as \"" << serviceName
                   << "\": " << ex;
    }
    LOG(INFO) << "Codec2 IComponentStore registered as \"" << serviceName << "\".";

    ABinderProcess_joinThreadPool();
    return 0;
}
