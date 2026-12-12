// Copyright 2026 6xyun
//
// cros-codecs stateless 解码器的 C ABI 入口。
//
// 设计：
//   - 每个 `RkvdecDecoder` 对应一个 `/dev/video1` 解码会话；
//   - `rkvdec_queue()` 接受一个 Annex-B access unit，拆成 NAL 放入内部
//     待处理队列（与 examples/ccdec 的做法一致），再尽力推进解码；
//   - 解码出的帧进入 ready 队列，`rkvdec_dequeue()` / `rkvdec_frame_copy()`
//     按显示顺序取出，写入 C2 GraphicBlock 的 YV12 平面；
//   - 8bit 源是 NV12，10bit（Main10）源是 packed NV15：优先 RGA2 硬件
//     10bit unpack，失败回退 CPU；帧句柄可跨线程交给拷贝 worker。

use std::cell::Cell;
use std::collections::VecDeque;
use std::fs::File;
use std::os::fd::{AsFd, AsRawFd, BorrowedFd, FromRawFd, IntoRawFd, RawFd};
use std::rc::Rc;
use std::sync::{Arc, Mutex, Once};
use std::time::Instant;

mod rga;

use cros_codecs::bitstream_utils::NalIterator;
use cros_codecs::codec::h264::parser::Nalu as H264Nalu;
use cros_codecs::codec::h265::parser::Nalu as H265Nalu;
use cros_codecs::decoder::stateless::DecodeError;
use cros_codecs::decoder::stateless::DynStatelessVideoDecoder;
use cros_codecs::decoder::stateless::StatelessDecoder;
use cros_codecs::decoder::stateless::StatelessVideoDecoder;
use cros_codecs::decoder::BlockingMode;
use cros_codecs::decoder::DecodedHandle;
use cros_codecs::decoder::DecoderEvent;
use cros_codecs::v4l2r::memory::{DmaBufHandle, DmaBufSource};
use cros_codecs::video_frame::v4l2_dmabuf_video_frame::V4l2DmabufVideoFrame;
use cros_codecs::video_frame::VideoFrame;
use cros_codecs::Fourcc;
use cros_codecs::Resolution;

const STATUS_OK: i32 = 0;
const STATUS_TRY_AGAIN: i32 = 1;
/// RGA 无法处理，且调用方没有提供 CPU 映射；保留帧句柄，让调用方 map 后重试。
const STATUS_NEED_CPU: i32 = 2;
const STATUS_ERROR: i32 = -1;

const CODEC_H264: u32 = 0;
const CODEC_HEVC: u32 = 1;

/// 与 `rkvdec_shim.h` 中的 `struct RkvdecFrameInfo` 保持一致。
#[repr(C)]
pub struct RkvdecFrameInfo {
    pub width: u32,
    pub height: u32,
    pub fourcc: u32,
    pub timestamp: u64,
    /// 从进入 next_frame 到拿到一帧（推进解码 + 等硬件）的耗时。
    pub wait_ns: u64,
    /// 该帧底层 dma-buf 的 fd（借用，有效期到 drop_frame/frame_copy）。
    /// 用于把解码输出直接交给 KMS/HWC，验证零拷贝直出。
    pub dmabuf_fd: i32,
    /// 外部 CAPTURE token；0 表示内部分配。
    pub buffer_token: u64,
    pub bytesperline: u32,
    pub coded_height: u32,
}

/// 目标平面（YV12 的 Y / U / V）。
///
/// `fd` >= 0 时表示该平面所属的 dmabuf，可交给 RGA 直接写入；
/// `offset` 是该平面在 fd 内的偏移（minigbm 的三个平面 fd 指向同一个
/// bo，偏移由 GetPlaneLayouts 给出）。`fd` < 0 时退化为 CPU 拷贝。
#[repr(C)]
pub struct RkvdecPlane {
    pub data: *mut u8,
    pub row_inc: u32,
    pub col_inc: u32,
    pub fd: i32,
    pub offset: u32,
}

/// 空闲 dma-buf fd 池：帧对象最后一个引用释放时，fd 自动还池，
/// 避免每帧重新 `cma_alloc`（4K 每帧 17MB，光清零就十几毫秒）。
#[derive(Debug)]
struct FdPool {
    free: Mutex<Vec<(RawFd, u32)>>,
}

impl FdPool {
    fn new() -> Self {
        Self {
            free: Mutex::new(Vec::new()),
        }
    }

    fn put(&self, fd: RawFd, size: u32) {
        match self.free.lock() {
            Ok(mut free) => free.push((fd, size)),
            // 锁坏了就正常关闭，避免泄漏。
            Err(_) => drop(unsafe { File::from_raw_fd(fd) }),
        }
    }

    fn take(&self, size: u32) -> Option<RawFd> {
        let mut free = self.free.lock().ok()?;
        let (fd, cached) = free.pop()?;
        if cached == size {
            Some(fd)
        } else {
            // 尺寸不匹配（分辨率变化还没清池），放回并放弃复用。
            free.push((fd, cached));
            None
        }
    }

    fn clear(&self) {
        if let Ok(mut free) = self.free.lock() {
            for (fd, _) in free.drain(..) {
                drop(unsafe { File::from_raw_fd(fd) });
            }
        }
    }
}

impl Drop for FdPool {
    fn drop(&mut self) {
        if let Ok(mut free) = self.free.lock() {
            for (fd, _) in free.drain(..) {
                drop(unsafe { File::from_raw_fd(fd) });
            }
        }
    }
}

/// dma-buf fd 的归还方式。
#[derive(Debug)]
enum FdOwner {
    /// 内部分配：drop 时还回 FdPool（按分配提示 size 复用）。
    Pool { pool: Arc<FdPool>, pool_size: u32 },
    /// 外部（C2 Surface）：drop 时通知调用方释放 GraphicBlock。
    External {
        token: u64,
        free: unsafe extern "C" fn(*mut std::ffi::c_void, u64),
        user: usize,
    },
}

/// 带归还语义的 dma-buf 源：drop 时把 fd 还回池子，而不是关闭。
#[derive(Debug)]
struct PooledFd {
    file: Option<File>,
    /// 实际 dma-buf 大小（vb2 的 attach 检查用这个值）。
    size: u64,
    owner: FdOwner,
}

impl PooledFd {
    fn token(&self) -> u64 {
        match self.owner {
            FdOwner::External { token, .. } => token,
            FdOwner::Pool { .. } => 0,
        }
    }
}

impl AsRawFd for PooledFd {
    fn as_raw_fd(&self) -> RawFd {
        self.file
            .as_ref()
            .expect("dma-buf already released")
            .as_raw_fd()
    }
}

impl AsFd for PooledFd {
    fn as_fd(&self) -> BorrowedFd<'_> {
        self.file
            .as_ref()
            .expect("dma-buf already released")
            .as_fd()
    }
}

impl DmaBufSource for PooledFd {
    fn len(&self) -> u64 {
        self.size
    }
}

impl Drop for PooledFd {
    fn drop(&mut self) {
        if let Some(file) = self.file.take() {
            let fd = file.into_raw_fd();
            match self.owner {
                FdOwner::Pool { ref pool, pool_size } => pool.put(fd, pool_size),
                FdOwner::External { token, free, user } => {
                    // 关闭我们持有的 fd；GraphicBlock 的生命周期由回调方负责。
                    unsafe {
                        nix::libc::close(fd);
                        free(user as *mut std::ffi::c_void, token);
                    }
                }
            }
        }
    }
}

type Frame = V4l2DmabufVideoFrame<PooledFd>;

pub struct RkvdecDecoder {
    decoder: DynStatelessVideoDecoder<Frame>,
    is_h264: bool,
    resolution: Rc<Cell<Resolution>>,
    ready: VecDeque<(Arc<Frame>, u64)>,
    pending: VecDeque<(Vec<u8>, u64)>,
    /// 已从 ready 取出、等待调用方提供目标平面的一帧。
    held: Option<(Arc<Frame>, u64)>,
    /// 诊断：`rkvdec_queue` 里推进解码与 pump 事件的累计耗时。
    queue_decode_ns: u64,
    queue_pump_ns: u64,
    /// 诊断：dma-buf 分配次数。
    alloc_count: Rc<Cell<u64>>,
    /// 空闲 dma-buf fd 池。
    fd_pool: Arc<FdPool>,
    // coded 尺寸（对齐后的解码缓冲）与显示尺寸（visible rect）。
    width: u32,
    height: u32,
    display_width: u32,
    display_height: u32,
    // 由调用方（C2 组件）提供的 dma-buf 分配回调：分配一块 CPU 可读的
    // buffer 给驱动写，返回 fd；失败返回负数。
    alloc: Option<unsafe extern "C" fn(*mut std::ffi::c_void, u32, u32, u32) -> i32>,
    alloc_user: *mut std::ffi::c_void,
    /// 外部 CAPTURE 分配（C2 Surface GraphicBlock），优先于 alloc。
    ext_alloc: Option<
        unsafe extern "C" fn(*mut std::ffi::c_void, u32, u32, u32, *mut u64) -> i32,
    >,
    ext_free: Option<unsafe extern "C" fn(*mut std::ffi::c_void, u64)>,
    ext_user: usize,
    /// RGA 直写会话（几何变化时重建）；失败后置 `rga_failed` 永久回退 CPU。
    rga: Option<rga::Rga>,
    rga_failed: bool,
    /// RGA 输出是否已做过一次抽样校验（与源帧逐字节对比）。
    rga_verified: bool,
    /// 源按 NV21 解释（U/V 对调）——RGA 色度语义校准结果。
    rga_src_nv21: bool,
    /// 当前几何下是否已经尝试过翻转源色度解释。
    rga_alt_tried: bool,
    /// RGA 路径状态：0 未尝试，1 生效，2 布局不兼容，其余为失败阶段码。
    rga_status: i32,
    /// 调试：两次校准尝试各自的抽样结果（每次 12 个字）。
    rga_debug: [u32; 24],
    /// 跳过 RGA 抽样校验（调试用：目标 buffer 是 cached 映射时，
    /// CPU 读回可能是旧缓存，校验会误判）。
    skip_verify: bool,
    /// 最近一次拷贝实际走的后端：0 = CPU，1 = RGA。
    copy_backend: i32,
    /// 解码过程中出现过不可恢复错误（粘性）。
    decode_error: bool,
    /// RGA `blit()` 分阶段累计耗时（纳秒，见 `rga::RGA_TIMING_SLOTS`）。
    rga_timing: [u64; rga::RGA_TIMING_SLOTS],
    /// RGA 分阶段单次最大耗时（纳秒）。
    rga_timing_max: [u64; rga::RGA_TIMING_SLOTS],
    /// RGA fd 槽位命中统计：[src_hit, src_miss, dst_hit, dst_miss]。
    rga_slots: [u64; 4],
}

fn make_decoder(codec: u32) -> Option<DynStatelessVideoDecoder<Frame>> {
    init_logging();
    match codec {
        CODEC_H264 => match StatelessDecoder::<cros_codecs::decoder::stateless::h264::H264, _>::new_v4l2(
            BlockingMode::NonBlocking,
        ) {
            Ok(decoder) => Some(decoder.into_trait_object()),
            Err(e) => {
                log::error!("rkvdec: H264 new_v4l2 failed: {e}");
                probe_decoder_devices();
                None
            }
        },
        CODEC_HEVC => match StatelessDecoder::<cros_codecs::decoder::stateless::h265::H265, _>::new_v4l2(
            BlockingMode::NonBlocking,
        ) {
            Ok(decoder) => Some(decoder.into_trait_object()),
            Err(e) => {
                log::error!("rkvdec: HEVC new_v4l2 failed: {e}");
                probe_decoder_devices();
                None
            }
        },
        _ => None,
    }
}

/// 初始化 Rust log 到 logcat。cros-codecs / v4l2r 的内部日志只有装了 logger
/// 才可见，否则解码器创建失败是完全静默的（上层只能看到 NO_MEMORY）。
fn init_logging() {
    static INIT: Once = Once::new();
    INIT.call_once(|| {
        android_logger::init_once(
            android_logger::Config::default()
                .with_tag("rkvdec")
                .with_max_level(log::LevelFilter::Debug),
        );
    });
}

/// cros-codecs 的 `enumerate_devices()` 要求同一个 video 节点同时满足：
/// 1. `REQBUFS(0)` on OUTPUT_MPLANE 成功；
/// 2. `REQBUFS(0)` on CAPTURE_MPLANE 成功；
/// 3. 能找到 bus_info/driver 匹配的 media 设备。
/// 任何一条不满足都会被静默跳过。这里在创建失败时把每个节点的判定结果
/// 打到 logcat，便于定位是哪一步不满足。
fn probe_decoder_devices() {
    use cros_codecs::v4l2r::device::queue::Queue;
    use cros_codecs::v4l2r::device::{Device, DeviceConfig};

    for n in 0..128usize {
        let path = format!("/dev/video{n}");
        let cfg = DeviceConfig::new().non_blocking_dqbuf();
        let device = match Device::open(std::path::Path::new(&path), cfg) {
            Ok(d) => Arc::new(d),
            Err(_) => continue,
        };
        let caps = device.caps();
        let out_ok = Queue::get_output_mplane_queue(device.clone()).is_ok();
        let cap_ok = Queue::get_capture_mplane_queue(device.clone()).is_ok();
        log::error!(
            "probe {path}: driver={:?} card={:?} bus={:?} out_mplane={} cap_mplane={}",
            caps.driver,
            caps.card,
            caps.bus_info,
            out_ok,
            cap_ok
        );
    }
    probe_media_devices();
}

#[repr(C)]
#[derive(Clone, Copy)]
struct MediaDeviceInfo {
    driver: [std::os::raw::c_char; 16],
    model: [std::os::raw::c_char; 32],
    serial: [std::os::raw::c_char; 40],
    bus_info: [std::os::raw::c_char; 32],
    media_version: u32,
    hw_revision: u32,
    driver_version: u32,
    reserved: [u32; 31],
}

impl Default for MediaDeviceInfo {
    fn default() -> Self {
        Self {
            driver: [0; 16],
            model: [0; 32],
            serial: [0; 40],
            bus_info: [0; 32],
            media_version: 0,
            hw_revision: 0,
            driver_version: 0,
            reserved: [0; 31],
        }
    }
}

cros_codecs::v4l2r::nix::ioctl_readwrite!(media_ioc_device_info, b'|', 0x00, MediaDeviceInfo);

fn cstr(bytes: &[std::os::raw::c_char]) -> String {
    let v: Vec<u8> = bytes
        .iter()
        .take_while(|&&c| c != 0)
        .map(|&c| c as u8)
        .collect();
    String::from_utf8_lossy(&v).trim().to_string()
}

fn probe_media_devices() {
    for n in 0..128usize {
        let path = format!("/dev/media{n}");
        let file = match File::options().read(true).write(true).open(&path) {
            Ok(f) => f,
            Err(_) => continue,
        };
        let mut info = MediaDeviceInfo::default();
        match unsafe { media_ioc_device_info(file.as_raw_fd(), &mut info) } {
            Ok(_) => log::error!(
                "probe {path}: driver={:?} model={:?} bus={:?}",
                cstr(&info.driver),
                cstr(&info.model),
                cstr(&info.bus_info)
            ),
            Err(e) => log::error!("probe {path}: MEDIA_IOC_DEVICE_INFO failed: {e}"),
        }
    }
}


/// 创建解码器。`codec`: 0 = H.264, 1 = HEVC。失败返回 NULL。
#[no_mangle]
pub extern "C" fn rkvdec_create(codec: u32) -> *mut RkvdecDecoder {
    let Some(decoder) = make_decoder(codec) else {
        return std::ptr::null_mut();
    };

    Box::into_raw(Box::new(RkvdecDecoder {
        decoder,
        is_h264: codec == CODEC_H264,
        resolution: Rc::new(Cell::new(Resolution {
            width: 0,
            height: 0,
        })),
        ready: VecDeque::new(),
        pending: VecDeque::new(),
        held: None,
        queue_decode_ns: 0,
        queue_pump_ns: 0,
        alloc_count: Rc::new(Cell::new(0)),
        fd_pool: Arc::new(FdPool::new()),
        width: 0,
        height: 0,
        display_width: 0,
        display_height: 0,
        alloc: None,
        alloc_user: std::ptr::null_mut(),
        ext_alloc: None,
        ext_free: None,
        ext_user: 0,
        rga: None,
        rga_failed: false,
        rga_verified: false,
        rga_src_nv21: false,
        rga_alt_tried: false,
        rga_status: 0,
        rga_debug: [0; 24],
        skip_verify: false,
        copy_backend: 0,
        decode_error: false,
        rga_timing: [0; rga::RGA_TIMING_SLOTS],
        rga_timing_max: [0; rga::RGA_TIMING_SLOTS],
        rga_slots: [0; 4],
    }))
}

/// NV12 的交错 UV（U,V,U,V...）拆到 YV12 的 U / V 两个平面。
///
/// 与之前 C++ 里的实现等价：colInc 为 1 时用 NEON 的 vld2 一次处理
/// 32 字节（天然解交织）；否则退回逐字节的跨列路径。
#[cfg(target_arch = "aarch64")]
unsafe fn split_uv(
    uv: *const u8,
    u: *mut u8,
    v: *mut u8,
    width: usize,
    u_col: usize,
    v_col: usize,
) {
    use core::arch::aarch64::*;
    let pairs = width / 2;
    if u_col == 1 && v_col == 1 {
        let mut x = 0;
        while x + 16 <= pairs {
            let de = vld2q_u8(uv.add(2 * x));
            vst1q_u8(u.add(x), de.0);
            vst1q_u8(v.add(x), de.1);
            x += 16;
        }
        while x < pairs {
            *u.add(x) = *uv.add(2 * x);
            *v.add(x) = *uv.add(2 * x + 1);
            x += 1;
        }
        return;
    }
    for x in 0..pairs {
        *u.add(x * u_col) = *uv.add(2 * x);
        *v.add(x * v_col) = *uv.add(2 * x + 1);
    }
}

#[cfg(not(target_arch = "aarch64"))]
unsafe fn split_uv(
    uv: *const u8,
    u: *mut u8,
    v: *mut u8,
    width: usize,
    u_col: usize,
    v_col: usize,
) {
    let pairs = width / 2;
    for x in 0..pairs {
        *u.add(x * u_col) = *uv.add(2 * x);
        *v.add(x * v_col) = *uv.add(2 * x + 1);
    }
}

impl RkvdecDecoder {
    /// 推进解码并取出下一帧（暂存在 held，等调用方提供目标平面）。
    fn take_ready(&mut self) -> Option<(Arc<Frame>, u64)> {
        if self.held.is_none() {
            // 解码错误不能吞掉：否则上层只会看到“永远没有帧”，无从定位。
            // 记成粘性错误，由 rkvdec_next_frame() 返回 STATUS_ERROR。
            if self.process_pending() == STATUS_ERROR {
                self.decode_error = true;
            }
            self.pump_events();
            if let Some(frame) = self.ready.pop_front() {
                self.held = Some(frame);
            }
        }
        self.held.clone()
    }

    /// 把 cros-codecs 的待处理事件全部收进 ready 队列。
    fn pump_events(&mut self) {
        while let Some(event) = self.decoder.next_event() {
            match event {
                DecoderEvent::FrameReady(handle) => {
                    let timestamp = handle.timestamp();
                    let _ = handle.sync();
                    let frame = handle.video_frame();
                    self.ready.push_back((frame, timestamp));
                }
                DecoderEvent::FormatChanged => {
                    // 分辨率变化后旧 buffer 尺寸不对，不能复用。
                    self.fd_pool.clear();
                    self.sync_resolution();
                }
            }
        }
    }

    fn sync_resolution(&mut self) {
        if let Some(info) = self.decoder.stream_info() {
            self.resolution.set(info.coded_resolution.clone());
            self.width = info.coded_resolution.width;
            self.height = info.coded_resolution.height;
            let display = info.display_resolution.clone();
            self.display_width = display.width;
            self.display_height = display.height;
        }
    }

    fn alloc_cb(&self, alloc_failed: Rc<Cell<bool>>) -> impl FnMut() -> Option<Frame> + 'static {
        // 只捕获 Rc/函数指针，不借用 self，避免与 decoder 的可变借用冲突。
        let resolution = self.resolution.clone();
        let alloc = self.alloc;
        let alloc_user = self.alloc_user;
        let ext_alloc = self.ext_alloc;
        let ext_free = self.ext_free;
        let ext_user = self.ext_user;
        let alloc_count = self.alloc_count.clone();
        let fd_pool = self.fd_pool.clone();
        move || {
            let (width, height) = {
                let r = resolution.get();
                (r.width, r.height)
            };
            if width == 0 || height == 0 {
                alloc_failed.set(true);
                return None;
            }
            let size = dmabuf_size(width, height);

            let make_frame = |fd: RawFd, owner: FdOwner| -> Option<Frame> {
                // allocator 可能分配的比请求的 size 大或小（例如 minigbm 会按
                // CTB 对齐并精确计算 colmv，不含这里的 256KB 余量）。vb2 的
                // vb2_dc_attach_dmabuf() 会检查 dma-buf 真实大小是否 >= 传入的
                // length，因此这里必须用 lseek 读到的实际大小，而不是提示值。
                let actual = unsafe { nix::libc::lseek(fd, 0, nix::libc::SEEK_END) };
                let frame_size = if actual > 0 { actual as usize } else { size as usize };
                let handle = DmaBufHandle(PooledFd {
                    // SAFETY: fd 由 allocator 或池子移交所有权。
                    file: Some(unsafe { File::from_raw_fd(fd) }),
                    size: frame_size as u64,
                    owner,
                });
                Some(Frame::new(
                    handle,
                    frame_size,
                    Fourcc::from(b"NV12"),
                    resolution.get(),
                ))
            };

            // 优先用外部（C2 Surface）缓冲；失败再回退内部分配。
            if let (Some(ext_alloc), Some(ext_free)) = (ext_alloc, ext_free) {
                let mut token: u64 = 0;
                let fd = unsafe { ext_alloc(ext_user as *mut std::ffi::c_void, width, height, size, &mut token) };
                if fd >= 0 {
                    return make_frame(
                        fd,
                        FdOwner::External {
                            token,
                            free: ext_free,
                            user: ext_user,
                        },
                    );
                }
            }

            // 优先复用已经彻底释放的 buffer（DPB/显示都不再引用）。
            let fd = match fd_pool.take(size) {
                Some(fd) => fd,
                None => {
                    let Some(alloc) = alloc else {
                        alloc_failed.set(true);
                        return None;
                    };
                    let fd = unsafe { alloc(alloc_user, width, height, size) };
                    if fd < 0 {
                        alloc_failed.set(true);
                        return None;
                    }
                    alloc_count.set(alloc_count.get() + 1);
                    fd
                }
            };

            make_frame(fd, FdOwner::Pool { pool: fd_pool.clone(), pool_size: size })
        }
    }

    /// 推进一个 NAL。返回 0 / TRY_AGAIN / ERROR。
    fn decode_one(&mut self, nalu: &[u8], timestamp: u64) -> i32 {
        // SPS/PPS 是独立 NAL，处理完后 stream_info 已更新，下一次
        // decode 之前把分辨率同步给 alloc_cb。
        self.sync_resolution();

        let alloc_failed = Rc::new(Cell::new(false));
        let mut alloc = self.alloc_cb(alloc_failed.clone());
        loop {
            match self.decoder.decode(timestamp, nalu, &mut alloc) {
                Ok(_) => return STATUS_OK,
                Err(DecodeError::CheckEvents) => {
                    self.pump_events();
                }
                Err(DecodeError::NotEnoughOutputBuffers(_)) => {
                    self.pump_events();
                    if alloc_failed.get() {
                        // 分配器已经没有可用 buffer：不要继续重试，把控制权
                        // 交回调用方，先 drain ready 队列再继续。
                        return STATUS_TRY_AGAIN;
                    }
                    if self.ready.is_empty() {
                        return STATUS_TRY_AGAIN;
                    }
                }
                Err(e) => {
                    eprintln!("rkvdec: decode error: {e:?}");
                    return STATUS_ERROR;
                }
            }
        }
    }

    /// 尽量把 pending 里的 NAL 都送进解码器。
    fn process_pending(&mut self) -> i32 {
        // 先 pop 再解码：避免持有 pending 的不可变借用时又可变借用 self。
        while let Some((nalu, timestamp)) = self.pending.pop_front() {
            match self.decode_one(&nalu, timestamp) {
                STATUS_OK => {}
                STATUS_TRY_AGAIN => {
                    self.pending.push_front((nalu, timestamp));
                    return STATUS_TRY_AGAIN;
                }
                _ => return STATUS_ERROR,
            }
        }
        STATUS_OK
    }
}

/// 分配 dma-buf 所需的大小：YUV + rkvdec 的 colmv 区 + 余量。
///
/// 驱动 `rkvdec_fill_decoded_pixfmt()` 会把 capture sizeimage 加上
/// `colmv_size()`（VDPU346 走 vdpu381 的 ops：128 * ceil(w/16) * ceil(h/16)），
/// vb2 在 QBUF 时检查 plane.length ≥ sizeimage，所以这里必须留够。
fn dmabuf_size(width: u32, height: u32) -> u32 {
    // 必须按宏块/CTB 对齐后再算，不能直接用 stream_info 的 coded 尺寸：
    // 例如 4K HEVC 的裁剪高度是 2160，驱动会按 CTB(64) 对齐到 2176 再算
    // sizeimage，少算 3840*16*1.5 ≈ 92KB 就会让 vb2 的
    // `vb2_plane_size < sizeimage` 检查失败（QBUF 直接 -EINVAL）。
    let aligned_w = (width + 63) & !63;
    let aligned_h = (height + 63) & !63;
    // 按 10bit（NV15，15 bit/px）分配：8bit（NV12，12 bit/px）同样满足。
    // 驱动对 NV15 的 sizeimage = bytesperline(5/4 * width) * height，
    // 按 NV12 分配会让 vb2 的 plane.length >= sizeimage 检查失败。
    let yuv = (aligned_w as u64) * (aligned_h as u64) * 15 / 8;
    let colmv = 128 * (aligned_w.div_ceil(16) as u64) * (aligned_h.div_ceil(16) as u64);
    (yuv + colmv + 256 * 1024) as u32
}

/// 注册 dma-buf 分配回调（必须在开始解码前调用）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_set_dmabuf_allocator(
    decoder: *mut RkvdecDecoder,
    alloc: Option<unsafe extern "C" fn(*mut std::ffi::c_void, u32, u32, u32) -> i32>,
    user: *mut std::ffi::c_void,
) {
    if decoder.is_null() {
        return;
    }
    let decoder = &mut *decoder;
    decoder.alloc = alloc;
    decoder.alloc_user = user;
}

/// 注册外部 CAPTURE 分配器（C2 Surface GraphicBlock 零拷贝路径）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_set_external_allocator(
    decoder: *mut RkvdecDecoder,
    alloc: Option<
        unsafe extern "C" fn(*mut std::ffi::c_void, u32, u32, u32, *mut u64) -> i32,
    >,
    free_cb: Option<unsafe extern "C" fn(*mut std::ffi::c_void, u64)>,
    user: *mut std::ffi::c_void,
) {
    if decoder.is_null() {
        return;
    }
    let decoder = &mut *decoder;
    decoder.ext_alloc = alloc;
    decoder.ext_free = free_cb;
    decoder.ext_user = user as usize;
}

/// 提交一个 Annex-B access unit。数据会被复制到内部队列。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_queue(
    decoder: *mut RkvdecDecoder,
    data: *const u8,
    len: usize,
    timestamp: u64,
) -> i32 {
    if decoder.is_null() {
        return STATUS_ERROR;
    }
    let decoder = &mut *decoder;
    if data.is_null() || len == 0 {
        return STATUS_OK;
    }
    let bitstream = std::slice::from_raw_parts(data, len);

    // C2 在这里给的 timestamp 是微秒，与 v4l2 buffer timestamp 一致，
    // 不需要做任何换算。
    if decoder.is_h264 {
        for nalu in NalIterator::<H264Nalu>::new(bitstream) {
            decoder
                .pending
                .push_back((nalu.as_ref().to_vec(), timestamp));
        }
    } else {
        for nalu in NalIterator::<H265Nalu>::new(bitstream) {
            decoder
                .pending
                .push_back((nalu.as_ref().to_vec(), timestamp));
        }
    }

    // 即使暂时没有输出缓冲（TRY_AGAIN），数据也已经收下，
    // 由后续的 next_frame() 继续推进。
    let t0 = Instant::now();
    let _ = decoder.process_pending();
    let t1 = Instant::now();
    decoder.pump_events();
    let t2 = Instant::now();
    decoder.queue_decode_ns += t1.duration_since(t0).as_nanos() as u64;
    decoder.queue_pump_ns += t2.duration_since(t1).as_nanos() as u64;
    STATUS_OK
}

/// 取下一帧的元数据，帧暂存在解码器内部，等待 `rkvdec_copy_frame()`
/// 或 `rkvdec_drop_frame()` 消费。返回 0 = 成功；1 = 暂无帧；-1 = 错误。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_next_frame(
    decoder: *mut RkvdecDecoder,
    info: *mut RkvdecFrameInfo,
) -> i32 {
    if decoder.is_null() || info.is_null() {
        return STATUS_ERROR;
    }
    let decoder = &mut *decoder;
    let t_start = Instant::now();
    let Some((frame, timestamp)) = decoder.take_ready() else {
        return if decoder.decode_error {
            STATUS_ERROR
        } else {
            STATUS_TRY_AGAIN
        };
    };
    let width = decoder.display_width;
    let height = decoder.display_height;
    if width == 0 || height == 0 {
        decoder.held = None;
        return STATUS_ERROR;
    }
    (*info).width = width;
    (*info).height = height;
    // 报告驱动实际输出的格式：8bit 是 NV12，Main10 是 NV15。
    (*info).fourcc = u32::from(frame.fourcc());
    (*info).timestamp = timestamp;
    (*info).wait_ns = t_start.elapsed().as_nanos() as u64;
    (*info).dmabuf_fd = frame.dmabuf_source().as_raw_fd();
    (*info).buffer_token = frame.dmabuf_source().token();
    (*info).bytesperline = frame.get_plane_pitch().first().copied().unwrap_or(0) as u32;
    (*info).coded_height = frame.capture_height();
    STATUS_OK
}

/// 目标布局是否适合 RGA 直写：紧凑三平面、dmabuf、偏移符合
/// `stride*height` 的约定。
///
/// 返回值是色度平面顺序：`Some(true)` 表示 V(Cr) 在低地址（Android YV12），
/// `Some(false)` 表示 U(Cb) 在前；`None` 表示布局不兼容。
unsafe fn rga_layout_ok(planes: *const RkvdecPlane, width: usize, height: usize) -> Option<bool> {
    let y = &*planes.add(0);
    let u = &*planes.add(1);
    let v = &*planes.add(2);
    if y.fd < 0 || u.fd < 0 || v.fd < 0 {
        return None;
    }
    if y.col_inc != 1 || u.col_inc != 1 || v.col_inc != 1 {
        return None;
    }
    let stride = y.row_inc as usize;
    if stride < width || u.row_inc as usize != stride / 2 || v.row_inc as usize != stride / 2 {
        return None;
    }
    // 平面偏移由调用方（C2）从 gralloc 布局给出，fd-only 路径没有 CPU 指针。
    let u_off = u.offset as usize;
    let v_off = v.offset as usize;
    // fd 指向整个 bo，驱动按 stride/height 自行计算 U/V 偏移，
    // 所以这里只需要确认 GraphicBlock 的真实偏移与驱动公式一致。
    let uv0 = stride * height;
    let uv1 = uv0 + (stride / 2) * (height / 2);
    if v_off == uv0 && u_off == uv1 {
        Some(true)
    } else if u_off == uv0 && v_off == uv1 {
        Some(false)
    } else {
        None
    }
}

/// RGA 首次成功后，抽样对比源 NV12 与目标 YV12 的前几个像素。
///
/// 这一步只在每个解码会话里做一次，用来确认 fd/偏移/平面顺序真的正确，
/// 而不是靠“画面看起来没问题”。抽样失败会重写整帧并永久回退 CPU。
unsafe fn verify_rga_copy(
    frame: &Frame,
    planes: *const RkvdecPlane,
    width: usize,
    height: usize,
    debug: &mut [u32; 12],
) -> bool {
    debug.fill(u32::MAX);
    let Ok(mapping) = frame.map() else {
        return false;
    };
    let src = mapping.get();
    if src.len() < 2 {
        return false;
    }
    let y = &*planes.add(0);
    let u = &*planes.add(1);
    let v = &*planes.add(2);
    if y.data.is_null() || u.data.is_null() || v.data.is_null() {
        return false;
    }
    debug[6] = *src[0].as_ptr() as u32;
    debug[7] = *y.data as u32;

    // 直接从目标 fd 再映射一次，确认 fd 与 C2 映射是不是同一块内存，
    // 以及 RGA 是否真的往这个 buffer 写了。
    let dst_fd = y.fd;
    if dst_fd >= 0 {
        let stride = y.row_inc as usize;
        let len = stride * height * 3 / 2;
        let p = nix::libc::mmap(
            std::ptr::null_mut(),
            len,
            nix::libc::PROT_READ,
            nix::libc::MAP_SHARED,
            dst_fd,
            0,
        );
        if p != nix::libc::MAP_FAILED {
            let base = p as *const u8;
            debug[8] = *base as u32;
            debug[9] = *base.add(width * height) as u32;
            debug[10] = *base.add(width * height + width * height / 4) as u32;
            debug[11] = 1;
            nix::libc::munmap(p, len);
        }
    }
    let samples = width.min(256);
    let mut y_mismatch = u32::MAX;
    for i in 0..samples {
        if *src[0].as_ptr().add(i) != *y.data.add(i) {
            y_mismatch = i as u32;
            break;
        }
    }
    debug[0] = y_mismatch;

    debug[2] = *src[1].as_ptr() as u32;
    debug[3] = *src[1].as_ptr().add(1) as u32;
    debug[4] = *v.data as u32;
    debug[5] = *u.data as u32;
    let mut uv_mismatch = u32::MAX;
    if y_mismatch == u32::MAX {
        for i in 0..samples / 2 {
            let su = *src[1].as_ptr().add(2 * i);
            let sv = *src[1].as_ptr().add(2 * i + 1);
            if su != *u.data.add(i) || sv != *v.data.add(i) {
                uv_mismatch = i as u32;
                break;
            }
        }
    }
    debug[1] = uv_mismatch;
    y_mismatch == u32::MAX && uv_mismatch == u32::MAX
}

/// 优先走 RGA 硬件搬运；不可用或失败时回退到 CPU 拷贝。
///
/// RGA 失败后置 `rga_failed` 永久回退——硬件搬运出错通常意味着格式/布局
/// 前提不成立，重试没有意义，而且 CPU 回退会把整帧重写一遍，数据仍然正确。
unsafe fn copy_frame(
    decoder: &mut RkvdecDecoder,
    frame: &Frame,
    planes: *const RkvdecPlane,
    width: usize,
    height: usize,
) -> i32 {
    // Main10 的 NV15 走 RGA2 的 10bit unpack（驱动补丁 0003），
    // 只有 RGA 不可用/失败时才回退 CPU 解包。
    let src_yuv10 = frame.fourcc() == Fourcc::from(b"NV15");
    let y = &*planes.add(0);
    let u = &*planes.add(1);
    let v = &*planes.add(2);
    let cpu_ready = !y.data.is_null() && !u.data.is_null() && !v.data.is_null();
    let layout = if decoder.rga_failed {
        None
    } else {
        rga_layout_ok(planes, width, height)
    };
    if layout.is_none() && !decoder.rga_failed {
        decoder.rga_status = 2;
    }
    let v_first = layout;
    if let Some(v_first) = v_first {
        let pitches = frame.get_plane_pitch();
        if pitches.len() < 2 || pitches[0] < width {
            decoder.rga_status = 3;
        }
        if pitches.len() >= 2 && pitches[0] >= width {
            let src_fd = frame.dmabuf_source().as_raw_fd();
            let src_len = frame.size() as u32;
            let dst_fd = (*planes).fd;
            let w = width as u32;
            let h = height as u32;
            let pitch = pitches[0] as u32;
            // RGA 的 S_FMT 需要像素宽度；行字节数（pitch）单独传，
            // NV15 下一行 4 个分量占 5 字节，两者不相等。
            let src_width = frame.resolution().width;
            let src_h = frame.capture_height();
            let dst_stride = (*planes).row_inc;
            let needs_new = match decoder.rga.as_ref() {
                Some(r) => !r.matches(
                    src_width,
                    pitch,
                    src_h,
                    dst_stride,
                    h,
                    w,
                    h,
                    v_first,
                    decoder.rga_src_nv21,
                    src_yuv10,
                ),
                None => true,
            };
            if needs_new {
                // 分辨率/布局变化：重建会话，并重新做一次抽样校验。
                decoder.rga = None;
                decoder.rga_verified = false;
                decoder.rga_alt_tried = false;
            }
            if !decoder.rga_verified && cpu_ready {
                // 在 C2 映射上写标记：RGA 正确时会被源数据覆盖；
                // 若读回仍是标记，说明 RGA 没写到这块内存。
                *y.data = 0xA5;
                *u.data = 0xB6;
                *v.data = 0xC7;
            }
            loop {
                if decoder.rga.is_none() {
                    match rga::Rga::new(
                        src_width,
                        pitch,
                        src_h,
                        dst_stride,
                        h,
                        w,
                        h,
                        v_first,
                        decoder.rga_src_nv21,
                        src_yuv10,
                    ) {
                        Ok(r) => decoder.rga = Some(r),
                        Err(code) => {
                            decoder.rga_status = code;
                            decoder.rga_failed = true;
                            break;
                        }
                    }
                }
                let result = match decoder.rga.as_ref() {
                    Some(r) => r.blit(src_fd, src_len, dst_fd),
                    None => Err(-1),
                };
                match result {
                    Ok(()) => {
                        if let Some(r) = decoder.rga.as_ref() {
                            let mut t = [0u64; rga::RGA_TIMING_SLOTS];
                            r.take_timing(&mut t);
                            for (i, v) in t.iter().enumerate() {
                                decoder.rga_timing[i] += v;
                            }
                            let mut tm = [0u64; rga::RGA_TIMING_SLOTS];
                            r.take_timing_max(&mut tm);
                            for (i, v) in tm.iter().enumerate() {
                                decoder.rga_timing_max[i] = decoder.rga_timing_max[i].max(*v);
                            }
                            let mut s = [0u64; 4];
                            r.take_slot_stats(&mut s);
                            for (i, v) in s.iter().enumerate() {
                                decoder.rga_slots[i] += v;
                            }
                        }
                        let attempt = usize::from(decoder.rga_alt_tried);
                        let mut debug = [u32::MAX; 12];
                        // NV15 由硬件 10bit unpack + 舍入完成，抽样校验按
                        // NV12 写的，不适用于 10bit；首帧由标记覆盖情况兜底。
                        // 抽样校验需要 CPU 映射；fd-only 路径只在首帧让 C2
                        // map 一次完成校准，之后全部走 fd。
                        let verified = decoder.rga_verified
                            || decoder.skip_verify
                            || src_yuv10
                            || (cpu_ready
                                && verify_rga_copy(frame, planes, width, height, &mut debug));
                        decoder.rga_debug[attempt * 12..attempt * 12 + 12].copy_from_slice(&debug);
                        if verified {
                            decoder.rga_verified = true;
                            decoder.rga_status = 1;
                            decoder.copy_backend = 1;
                            return STATUS_OK;
                        }
                        if !cpu_ready {
                            // 帧已经由 RGA 搬运，但首帧校准需要 CPU 指针。
                            // 保留帧句柄和会话，让 C2 map 后重试。
                            return STATUS_NEED_CPU;
                        }
                        // 抽样不一致：先去掉这个会话，换一种源色度解释重试一次。
                        // （驱动对 YVU420 的 plane 顺序与硬件 UV swap 语义
                        // 在不同版本上可能不同，这里做一次性自校准。）
                        decoder.rga = None;
                        if !decoder.rga_alt_tried {
                            decoder.rga_alt_tried = true;
                            decoder.rga_src_nv21 = !decoder.rga_src_nv21;
                            continue;
                        }
                        // 第一次尝试的 Y/UV 抽样结果决定状态码，方便定位。
                        decoder.rga_status = if decoder.rga_debug[0] != u32::MAX {
                            13
                        } else {
                            14
                        };
                        decoder.rga_failed = true;
                        break;
                    }
                    Err(code) => {
                        // 丢弃会话，后面的帧全部回退 CPU。
                        decoder.rga_status = code;
                        decoder.rga = None;
                        decoder.rga_failed = true;
                        break;
                    }
                }
            }
        }
    }
    // RGA 不可用/失败：调用方没给 CPU 映射时把帧保留在句柄里，
    // 由 C2 map 目标块后重试。
    if !cpu_ready {
        return STATUS_NEED_CPU;
    }
    if src_yuv10 {
        decoder.copy_backend = 2;
        return copy_cpu_nv15(frame, planes, width, height);
    }
    decoder.copy_backend = 0;
    copy_cpu(frame, planes, width, height)
}

/// NV15 的一行分量（Y 或 Cb/Cr 交织）解包到 8bit。
///
/// NV15 不是“高 8 位在 4 个字节、低 2 位在最后 1 个字节”，而是 4 个 10bit
/// 分量按顺序位流打包进 5 字节（小端）：
///
/// ```text
/// b0 = v0[7:0]
/// b1 = v1[5:0] | v0[9:8] << 6
/// b2 = v2[3:0] | v1[9:6] << 4
/// b3 = v3[1:0] | v2[9:4] << 2
/// b4 = v3[9:2]
/// ```
///
/// 转 8bit（`>>2`）后可以直接从 5 字节拼出 4 字节，不需要构造 10bit 中间值：
///
/// ```text
/// out0 = (b0 >> 2) | (b1 & 0x03) << 6
/// out1 = (b1 >> 4) | (b2 & 0x0f) << 4
/// out2 = (b2 >> 6) | (b3 & 0x3f) << 2
/// out3 = b4
/// ```
///
/// 参考 `Documentation/userspace-api/media/v4l/pixfmt-yuv-planar.rst` 的 NV15 小节，
/// 并用设备导出的 NV15 与 ffmpeg 10bit 参考逐像素校验过。
#[cfg(target_arch = "aarch64")]
const fn nv15_idx_a(component: usize) -> [u8; 16] {
    let mut idx = [255u8; 16];
    let mut group = 0;
    while group < 12 {
        idx[group] = (group * 5 + component) as u8;
        group += 1;
    }
    idx
}

#[cfg(target_arch = "aarch64")]
const fn nv15_idx_b(component: usize) -> [u8; 16] {
    let mut idx = [255u8; 16];
    let mut group = 12;
    while group < 16 {
        // 第二个 64 字节窗口从第 16 字节开始，组的起点相应减 16。
        idx[group] = (group * 5 + component - 16) as u8;
        group += 1;
    }
    idx
}

/// 一次解包 16 组（80 字节输入 → 64 个 8bit 样本）。
///
/// 用两张 64 字节的 tbl 表覆盖 80 字节输入：表 A 从 src+0 开始覆盖组
/// 0..11，表 B 从 src+16 开始覆盖组 12..15。越界索引写成 255，
/// ARM 的 `tbl` 对越界索引返回 0，正好可以直接 OR 合并两张表。
#[cfg(target_arch = "aarch64")]
#[inline]
unsafe fn nv15_unpack16(src: *const u8) -> core::arch::aarch64::uint8x16x4_t {
    use core::arch::aarch64::*;

    const IDX_A: [[u8; 16]; 5] = [
        nv15_idx_a(0),
        nv15_idx_a(1),
        nv15_idx_a(2),
        nv15_idx_a(3),
        nv15_idx_a(4),
    ];
    const IDX_B: [[u8; 16]; 5] = [
        nv15_idx_b(0),
        nv15_idx_b(1),
        nv15_idx_b(2),
        nv15_idx_b(3),
        nv15_idx_b(4),
    ];

    let v0 = vld1q_u8(src);
    let v1 = vld1q_u8(src.add(16));
    let v2 = vld1q_u8(src.add(32));
    let v3 = vld1q_u8(src.add(48));
    let v4 = vld1q_u8(src.add(64));
    let table_lo = uint8x16x4_t(v0, v1, v2, v3);
    let table_hi = uint8x16x4_t(v1, v2, v3, v4);

    let mut bytes = [vdupq_n_u8(0); 5];
    let mut c = 0;
    while c < 5 {
        let idx_a = vld1q_u8(IDX_A[c].as_ptr());
        let idx_b = vld1q_u8(IDX_B[c].as_ptr());
        bytes[c] = vorrq_u8(vqtbl4q_u8(table_lo, idx_a), vqtbl4q_u8(table_hi, idx_b));
        c += 1;
    }

    let mask2 = vdupq_n_u8(0x03);
    let mask4 = vdupq_n_u8(0x0f);
    let mask6 = vdupq_n_u8(0x3f);
    // out0 = (b0 >> 2) | (b1 & 0x03) << 6
    let out0 = vorrq_u8(
        vshrq_n_u8::<2>(bytes[0]),
        vshlq_n_u8::<6>(vandq_u8(bytes[1], mask2)),
    );
    // out1 = (b1 >> 4) | (b2 & 0x0f) << 4
    let out1 = vorrq_u8(
        vshrq_n_u8::<4>(bytes[1]),
        vshlq_n_u8::<4>(vandq_u8(bytes[2], mask4)),
    );
    // out2 = (b2 >> 6) | (b3 & 0x3f) << 2
    let out2 = vorrq_u8(
        vshrq_n_u8::<6>(bytes[2]),
        vshlq_n_u8::<2>(vandq_u8(bytes[3], mask6)),
    );
    let out3 = bytes[4];
    uint8x16x4_t(out0, out1, out2, out3)
}

#[inline]
unsafe fn nv15_row_to_u8(src: *const u8, dst: *mut u8, samples: usize, dst_col: usize) {
    #[inline]
    unsafe fn unpack(s: *const u8) -> [u8; 4] {
        let b0 = *s as u32;
        let b1 = *s.add(1) as u32;
        let b2 = *s.add(2) as u32;
        let b3 = *s.add(3) as u32;
        [
            ((b0 >> 2) | ((b1 & 0x03) << 6)) as u8,
            ((b1 >> 4) | ((b2 & 0x0f) << 4)) as u8,
            ((b2 >> 6) | ((b3 & 0x3f) << 2)) as u8,
            *s.add(4),
        ]
    }

    let groups = samples / 4;
    if dst_col == 1 {
        let mut done = 0;
        #[cfg(target_arch = "aarch64")]
        {
            use core::arch::aarch64::vst4q_u8;
            let chunks = groups / 16;
            for c in 0..chunks {
                let q = nv15_unpack16(src.add(c * 80));
                vst4q_u8(dst.add(c * 64), q);
            }
            done = chunks * 16;
        }
        // 紧凑布局（YV12 的 Y 平面都是 col_inc=1）：每组 4 字节一次写完。
        for g in done..groups {
            let v = unpack(src.add(g * 5));
            std::ptr::write_unaligned(dst.add(g * 4).cast::<u32>(), u32::from_le_bytes(v));
        }
        let tail = samples % 4;
        if tail > 0 {
            let v = unpack(src.add(groups * 5));
            for k in 0..tail {
                *dst.add(groups * 4 + k) = v[k];
            }
        }
        return;
    }
    // 非紧凑布局：逐字节写入（现有调用不会走到这里，保留正确性）。
    for g in 0..groups {
        let v = unpack(src.add(g * 5));
        for k in 0..4 {
            *dst.add((g * 4 + k) * dst_col) = v[k];
        }
    }
    let tail = samples % 4;
    if tail > 0 {
        let v = unpack(src.add(groups * 5));
        for k in 0..tail {
            *dst.add((groups * 4 + k) * dst_col) = v[k];
        }
    }
}

/// NV15 的交织色度（Cb,Cr,Cb,Cr）拆到 YV12 的 U / V 平面。
///
/// 打包规则与亮度的顺序位流相同，只是 4 个分量依次是 Cb0、Cr0、Cb1、Cr1。
#[inline]
unsafe fn nv15_uv_row_to_planes(
    src: *const u8,
    u: *mut u8,
    v: *mut u8,
    samples: usize,
    u_col: usize,
    v_col: usize,
) {
    #[inline]
    unsafe fn unpack(s: *const u8) -> [u8; 4] {
        let b0 = *s as u32;
        let b1 = *s.add(1) as u32;
        let b2 = *s.add(2) as u32;
        let b3 = *s.add(3) as u32;
        [
            ((b0 >> 2) | ((b1 & 0x03) << 6)) as u8,
            ((b1 >> 4) | ((b2 & 0x0f) << 4)) as u8,
            ((b2 >> 6) | ((b3 & 0x3f) << 2)) as u8,
            *s.add(4),
        ]
    }

    let groups = samples / 4;
    if u_col == 1 && v_col == 1 {
        let mut done = 0;
        #[cfg(target_arch = "aarch64")]
        {
            use core::arch::aarch64::{vst1q_u8, vzip1q_u8, vzip2q_u8};
            let chunks = groups / 16;
            for c in 0..chunks {
                let q = nv15_unpack16(src.add(c * 80));
                // q = Cb0, Cr0, Cb1, Cr1（各 16 个组）。
                let cb0 = q.0;
                let cr0 = q.1;
                let cb1 = q.2;
                let cr1 = q.3;
                let u_lo = vzip1q_u8(cb0, cb1);
                let u_hi = vzip2q_u8(cb0, cb1);
                let v_lo = vzip1q_u8(cr0, cr1);
                let v_hi = vzip2q_u8(cr0, cr1);
                let base = c * 32;
                vst1q_u8(u.add(base), u_lo);
                vst1q_u8(u.add(base + 16), u_hi);
                vst1q_u8(v.add(base), v_lo);
                vst1q_u8(v.add(base + 16), v_hi);
            }
            done = chunks * 16;
        }
        // 两个相邻色度样本一次 16 位写完。
        for g in done..groups {
            let x = unpack(src.add(g * 5));
            let cb = u16::from_le_bytes([x[0], x[2]]);
            let cr = u16::from_le_bytes([x[1], x[3]]);
            std::ptr::write_unaligned(u.add(g * 2).cast::<u16>(), cb);
            std::ptr::write_unaligned(v.add(g * 2).cast::<u16>(), cr);
        }
        let tail = samples % 4;
        if tail > 0 {
            let x = unpack(src.add(groups * 5));
            let start = groups * 2;
            for k in 0..tail {
                let index = start + k / 2;
                if k % 2 == 0 {
                    *u.add(index) = x[k];
                } else {
                    *v.add(index) = x[k];
                }
            }
        }
        return;
    }
    for g in 0..groups {
        let x = unpack(src.add(g * 5));
        for (k, value) in x.iter().enumerate() {
            let index = g * 2 + k / 2;
            if k % 2 == 0 {
                *u.add(index * u_col) = *value;
            } else {
                *v.add(index * v_col) = *value;
            }
        }
    }
    let tail = samples % 4;
    if tail > 0 {
        let x = unpack(src.add(groups * 5));
        let start = groups * 2;
        for k in 0..tail {
            let index = start + k / 2;
            if k % 2 == 0 {
                *u.add(index * u_col) = x[k];
            } else {
                *v.add(index * v_col) = x[k];
            }
        }
    }
}

/// NV15（HEVC Main10）→ YV12：只取高 8 位，色度解交织。
unsafe fn copy_cpu_nv15(
    frame: &Frame,
    planes: *const RkvdecPlane,
    width: usize,
    height: usize,
) -> i32 {
    let pitches = frame.get_plane_pitch();
    let Ok(mapping) = frame.map() else {
        return STATUS_ERROR;
    };
    let src = mapping.get();
    if src.len() < 2 || pitches.len() < 2 {
        return STATUS_ERROR;
    }
    let y = &*planes.add(0);
    let u = &*planes.add(1);
    let v = &*planes.add(2);
    if y.data.is_null() || u.data.is_null() || v.data.is_null() {
        return STATUS_ERROR;
    }
    // 每行 4 个分量占 5 字节；行距按驱动给出，可能带 padding。
    // 尾部不足 4 个分量时，最后仍是一个完整的 5 字节组。
    let groups = width / 4 + usize::from(width % 4 != 0);
    let y_row_bytes = groups * 5;
    let uv_row_bytes = y_row_bytes;
    if src[0].len() < pitches[0] * height || pitches[1] * (height / 2) > src[1].len() {
        return STATUS_ERROR;
    }
    if pitches[0] < y_row_bytes || pitches[1] < uv_row_bytes {
        return STATUS_ERROR;
    }
    // CPU 解包只作为 RGA 不可用时的 fallback（4K 约 30ms+）。
    // 主路径是 RGA2 硬件 10bit unpack，见 rga.rs。
    for row in 0..height {
        nv15_row_to_u8(
            src[0].as_ptr().add(row * pitches[0]),
            y.data.add(row * y.row_inc as usize),
            width,
            y.col_inc as usize,
        );
    }
    for row in 0..height / 2 {
        nv15_uv_row_to_planes(
            src[1].as_ptr().add(row * pitches[1]),
            u.data.add(row * u.row_inc as usize),
            v.data.add(row * v.row_inc as usize),
            width,
            u.col_inc as usize,
            v.col_inc as usize,
        );
    }
    STATUS_OK
}

/// 把 `rkvdec_next_frame()` 暂存的帧直接写入目标平面（YV12）。
///
/// 返回 0 = 成功；-1 = 错误（出错时暂存帧已被丢弃）。
unsafe fn copy_cpu(frame: &Frame, planes: *const RkvdecPlane, width: usize, height: usize) -> i32 {
    let pitches = frame.get_plane_pitch();
    let Ok(mapping) = frame.map() else {
        return STATUS_ERROR;
    };
    let src = mapping.get();
    if src.len() < 2 || pitches.len() < 2 {
        return STATUS_ERROR;
    }
    let y = &*planes.add(0);
    let u = &*planes.add(1);
    let v = &*planes.add(2);
    if y.data.is_null() || u.data.is_null() || v.data.is_null() {
        return STATUS_ERROR;
    }
    if src[0].len() < pitches[0] * height || src[1].len() < pitches[1] * (height / 2) {
        return STATUS_ERROR;
    }
    // 行距与宽度一致时可以整块拷贝：libc 对 8MB 级的大块会走非临时存，
    // 比逐行 3840 字节的小拷贝快不少（4K 的 Y 占整帧 2/3 的数据量）。
    if pitches[0] == width && y.row_inc as usize == width {
        std::ptr::copy_nonoverlapping(src[0].as_ptr(), y.data, width * height);
    } else {
        for row in 0..height {
            std::ptr::copy_nonoverlapping(
                src[0].as_ptr().add(row * pitches[0]),
                y.data.add(row * y.row_inc as usize),
                width,
            );
        }
    }
    for row in 0..height / 2 {
        split_uv(
            src[1].as_ptr().add(row * pitches[1]),
            u.data.add(row * u.row_inc as usize),
            v.data.add(row * v.row_inc as usize),
            width,
            u.col_inc as usize,
            v.col_inc as usize,
        );
    }
    STATUS_OK
}

/// 把 `rkvdec_next_frame()` 暂存的帧直接写入目标平面（YV12）。
///
/// 返回 0 = 成功；-1 = 错误（出错时暂存帧已被回收）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_copy_frame(
    decoder: *mut RkvdecDecoder,
    planes: *const RkvdecPlane,
    plane_count: u32,
) -> i32 {
    if decoder.is_null() || planes.is_null() || plane_count < 3 {
        return STATUS_ERROR;
    }
    let decoder = &mut *decoder;
    let Some((frame, _timestamp)) = decoder.held.take() else {
        return STATUS_ERROR;
    };
    let width = decoder.display_width as usize;
    let height = decoder.display_height as usize;
    let rc = if width == 0 || height == 0 {
        STATUS_ERROR
    } else {
        copy_frame(decoder, &frame, planes, width, height)
    };
    // frame 在这里 drop；PooledFd 会把 fd 还回池子。
    drop(frame);
    rc
}

/// 从解码器取出的一帧，可跨线程搬运。
///
/// 解码线程用 `rkvdec_take_frame()` 把 `rkvdec_next_frame()` 暂存的帧移出，
/// 交给拷贝线程调用 `rkvdec_frame_copy()`。这样 RGA 搬运可以与下一帧的解码
/// 并行。句柄的所有权随调用转移：`rkvdec_frame_copy()` 或
/// `rkvdec_frame_drop()` 必须被调用一次。
pub struct RkvdecFrameHandle {
    frame: Arc<Frame>,
    width: u32,
    height: u32,
}

/// 把暂存的帧移出解码器，交给调用方（可跨线程）。返回 0 = 成功。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_take_frame(
    decoder: *mut RkvdecDecoder,
    out: *mut *mut RkvdecFrameHandle,
) -> i32 {
    if decoder.is_null() || out.is_null() {
        return STATUS_ERROR;
    }
    let decoder = &mut *decoder;
    let Some((frame, _timestamp)) = decoder.held.take() else {
        return STATUS_TRY_AGAIN;
    };
    let width = decoder.display_width;
    let height = decoder.display_height;
    if width == 0 || height == 0 {
        return STATUS_ERROR;
    }
    *out = Box::into_raw(Box::new(RkvdecFrameHandle {
        frame,
        width,
        height,
    }));
    STATUS_OK
}

/// 把句柄里的帧写入目标平面（优先 RGA，失败回退 CPU），然后释放句柄。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_frame_copy(
    decoder: *mut RkvdecDecoder,
    handle: *mut RkvdecFrameHandle,
    planes: *const RkvdecPlane,
    plane_count: u32,
) -> i32 {
    if handle.is_null() {
        return STATUS_ERROR;
    }
    if decoder.is_null() || planes.is_null() || plane_count < 3 {
        // 参数错误：句柄所有权仍然交给这里，直接释放。
        drop(Box::from_raw(handle));
        return STATUS_ERROR;
    }
    let handle_ref = &*handle;
    if handle_ref.width == 0 || handle_ref.height == 0 {
        drop(Box::from_raw(handle));
        return STATUS_ERROR;
    }
    let decoder = &mut *decoder;
    let rc = copy_frame(
        decoder,
        &handle_ref.frame,
        planes,
        handle_ref.width as usize,
        handle_ref.height as usize,
    );
    // NEED_CPU：帧还等着 CPU 映射，句柄不能被释放，交给调用方重试。
    if rc != STATUS_NEED_CPU {
        drop(Box::from_raw(handle));
    }
    rc
}

/// 丢弃句柄（取块/映射失败、flush 等路径）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_frame_drop(handle: *mut RkvdecFrameHandle) {
    if !handle.is_null() {
        drop(Box::from_raw(handle));
    }
}

/// 最近一次拷贝使用的后端：0 = CPU，1 = RGA。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_copy_backend(decoder: *mut RkvdecDecoder) -> i32 {
    if decoder.is_null() {
        return 0;
    }
    (*decoder).copy_backend
}

/// RGA 路径状态（0 未尝试 / 1 生效 / 2 布局不兼容 / 其余是失败阶段码）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_get_rga_status(decoder: *mut RkvdecDecoder) -> i32 {
    if decoder.is_null() {
        return -1;
    }
    (*decoder).rga_status
}

/// 跳过 RGA 抽样校验（调试开关；不影响拷贝路径）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_set_skip_verify(decoder: *mut RkvdecDecoder, skip: i32) {
    if decoder.is_null() {
        return;
    }
    (*decoder).skip_verify = skip != 0;
}

/// 调试：禁用 RGA 直写，强制走 CPU 拷贝（1 = 禁用）。
///
/// 用于在同一个内核上做 RGA / CPU 的 A/B 对照。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_set_rga_disabled(decoder: *mut RkvdecDecoder, disabled: i32) {
    if decoder.is_null() {
        return;
    }
    let d = &mut *decoder;
    d.rga = None;
    d.rga_failed = disabled != 0;
    d.rga_status = if disabled != 0 { 4 } else { 0 };
    d.rga_verified = false;
}

/// 读取并清零 RGA `blit()` 的分阶段累计耗时（纳秒）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_get_rga_timing(decoder: *mut RkvdecDecoder, out: *mut u64) {
    if decoder.is_null() || out.is_null() {
        return;
    }
    let d = &mut *decoder;
    for (i, v) in d.rga_timing.iter_mut().enumerate() {
        *out.add(i) = *v;
        *v = 0;
    }
}

/// 读取并清零 RGA blit 各阶段的单次最大耗时（纳秒）：
/// out[0]=QBUF(src) out[1]=QBUF(dst) out[2]=DQBUF(capture) out[3]=DQBUF(src)。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_get_rga_timing_max(decoder: *mut RkvdecDecoder, out: *mut u64) {
    if decoder.is_null() || out.is_null() {
        return;
    }
    let d = &mut *decoder;
    for (i, v) in d.rga_timing_max.iter_mut().enumerate() {
        *out.add(i) = *v;
        *v = 0;
    }
}

/// 读取并清零 RGA fd 槽位的命中统计：[src_hit, src_miss, dst_hit, dst_miss]。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_get_rga_slot_stats(decoder: *mut RkvdecDecoder, out: *mut u64) {
    if decoder.is_null() || out.is_null() {
        return;
    }
    let d = &mut *decoder;
    for (i, v) in d.rga_slots.iter_mut().enumerate() {
        *out.add(i) = *v;
        *v = 0;
    }
}

/// 调试：拷贝两次校准尝试的抽样结果（16 个 u32）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_get_rga_debug(decoder: *mut RkvdecDecoder, out: *mut u32) {
    if decoder.is_null() || out.is_null() {
        return;
    }
    let src = (*decoder).rga_debug;
    std::ptr::copy_nonoverlapping(src.as_ptr(), out, src.len());
}

/// 丢弃 `rkvdec_next_frame()` 暂存的帧（取块/映射失败时调用）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_drop_frame(decoder: *mut RkvdecDecoder) {
    if decoder.is_null() {
        return;
    }
    let decoder = &mut *decoder;
    // frame 在这里 drop；PooledFd 会把 fd 还回池子。
    let _ = decoder.held.take();
}

/// 取出一帧，拷贝成紧凑 NV12 写入 `dst`（仅供 `rkvdec_shim_test` 使用）。
///
/// 返回 0 = 成功；1 = 暂无帧（稍后重试）；-1 = 错误。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_dequeue(
    decoder: *mut RkvdecDecoder,
    dst: *mut u8,
    dst_capacity: usize,
    info: *mut RkvdecFrameInfo,
) -> i32 {
    if decoder.is_null() || dst.is_null() || info.is_null() {
        return STATUS_ERROR;
    }
    let decoder = &mut *decoder;
    let t_start = Instant::now();
    let _ = decoder.process_pending();
    decoder.pump_events();
    let t_ready = Instant::now();

    let Some((frame, timestamp)) = decoder.ready.pop_front() else {
        return STATUS_TRY_AGAIN;
    };

    // 解码缓冲按 coded 尺寸（例如 1920x1088）分配，输出按 visible
    // 尺寸（1920x1080）裁剪，避免把底部的对齐 padding 交给上层。
    let width = decoder.display_width as usize;
    let height = decoder.display_height as usize;
    if width == 0 || height == 0 {
        return STATUS_ERROR;
    }
    let needed = width * height * 3 / 2;
    if dst_capacity < needed {
        return STATUS_ERROR;
    }

    let pitches = frame.get_plane_pitch();
    let Ok(mapping) = frame.map() else {
        return STATUS_ERROR;
    };
    let planes = mapping.get();
    if planes.len() < 2 || pitches.len() < 2 {
        return STATUS_ERROR;
    }

    let dst = std::slice::from_raw_parts_mut(dst, dst_capacity);
    for y in 0..height {
        let src = &planes[0][y * pitches[0]..y * pitches[0] + width];
        dst[y * width..(y + 1) * width].copy_from_slice(src);
    }
    let uv_offset = width * height;
    for y in 0..height / 2 {
        let src = &planes[1][y * pitches[1]..y * pitches[1] + width];
        let start = uv_offset + y * width;
        dst[start..start + width].copy_from_slice(src);
    }

    (*info).width = width as u32;
    (*info).height = height as u32;
    (*info).fourcc = u32::from(Fourcc::from(b"NV12"));
    (*info).timestamp = timestamp;
    (*info).wait_ns = t_ready.duration_since(t_start).as_nanos() as u64;

    STATUS_OK
}

/// Flush：结束当前序列，把剩余帧全部推入 ready 队列。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_flush(decoder: *mut RkvdecDecoder) -> i32 {
    if decoder.is_null() {
        return STATUS_ERROR;
    }
    let decoder = &mut *decoder;

    // 尽力把 pending 送完；没有输出缓冲时先返回，让调用方继续 dequeue，
    // 等缓冲回收后再调用一次 flush。
    if decoder.process_pending() == STATUS_TRY_AGAIN {
        return STATUS_TRY_AGAIN;
    }
    if decoder.decoder.flush().is_err() {
        eprintln!("rkvdec: flush failed");
        return STATUS_ERROR;
    }

    decoder.pump_events();
    STATUS_OK
}

#[no_mangle]
pub unsafe extern "C" fn rkvdec_destroy(decoder: *mut RkvdecDecoder) {
    if !decoder.is_null() {
        drop(Box::from_raw(decoder));
    }
}

/// 诊断：dma-buf 分配次数。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_get_alloc_count(decoder: *const RkvdecDecoder) -> u64 {
    if decoder.is_null() {
        return 0;
    }
    (*decoder).alloc_count.get()
}

/// 诊断：`rkvdec_queue` 内两段耗时（自上次清零以来的累计值）。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_get_queue_timing(
    decoder: *const RkvdecDecoder,
    decode_ns: *mut u64,
    pump_ns: *mut u64,
) -> i32 {
    if decoder.is_null() || decode_ns.is_null() || pump_ns.is_null() {
        return STATUS_ERROR;
    }
    let decoder = &*decoder;
    *decode_ns = decoder.queue_decode_ns;
    *pump_ns = decoder.queue_pump_ns;
    STATUS_OK
}

/// 清空诊断计数。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_reset_queue_timing(decoder: *mut RkvdecDecoder) {
    if decoder.is_null() {
        return;
    }
    let decoder = &mut *decoder;
    decoder.queue_decode_ns = 0;
    decoder.queue_pump_ns = 0;
}

/// 当前序列的 coded 分辨率，用于 C2 组件上报格式。
#[no_mangle]
pub unsafe extern "C" fn rkvdec_get_size(
    decoder: *const RkvdecDecoder,
    width: *mut u32,
    height: *mut u32,
) -> i32 {
    if decoder.is_null() || width.is_null() || height.is_null() {
        return STATUS_ERROR;
    }
    let decoder = &*decoder;
    *width = decoder.width;
    *height = decoder.height;
    STATUS_OK
}
