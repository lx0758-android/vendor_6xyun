// Copyright 2026 6xyun
//
// 用主线 rockchip-rga（V4L2 mem2mem）把解码器输出的 NV12 直接搬运到
// Codec2 输出 GraphicBlock 的 YV12 三个平面，替代 CPU memcpy。
//
// 硬件模型：
//   OUTPUT  : NV12，单平面 dmabuf（rkvdec 的 CMA capture buffer）
//   CAPTURE : YVU420，单平面 dmabuf（minigbm 的 YV12 bo）
//
// minigbm 的 HAL_PIXEL_FORMAT_YV12 对应 DRM_FORMAT_YVU420_ANDROID，
// 布局是 Y / Cr / Cb 三平面（V 在低地址）、行距分别为 stride 和 stride/2，
// 紧凑排列。色度平面偏移是：
//   plane1(Cr) = stride * height
//   plane2(Cb) = plane1 + (stride / 2) * (height / 2)
// 主线 RGA 驱动对 V4L2_PIX_FMT_YVU420 使用同样的偏移，但原始代码把
// plane1 当成 Cb（u_off = offsets[1]），这是驱动 bug；见
// patches/kernel/rga/0002-rga-yvu420-plane-order.patch。
// 三个平面 fd 是同一个 bo 的导出（cros_gralloc 的 drv_prime_bo_export
// 忽略 plane 参数），所以把 fd0 交给 RGA 就能直接写进去。
//
// 驱动本身通过 vb2_dma_sg + 内部 MMU 描述表访问 dmabuf，不要求物理连续。

use std::cell::RefCell;
use std::ffi::c_int;
use std::fs::{File, OpenOptions};
use std::os::fd::{AsRawFd, RawFd};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::Instant;

use cros_codecs::v4l2r::bindings as v4l2;

nix::ioctl_readwrite!(vidioc_s_fmt, b'V', 5, v4l2::v4l2_format);
nix::ioctl_readwrite!(vidioc_reqbufs, b'V', 8, v4l2::v4l2_requestbuffers);
nix::ioctl_readwrite!(vidioc_qbuf, b'V', 15, v4l2::v4l2_buffer);
nix::ioctl_readwrite!(vidioc_dqbuf, b'V', 17, v4l2::v4l2_buffer);
nix::ioctl_write_ptr!(vidioc_streamon, b'V', 18, c_int);
nix::ioctl_write_ptr!(vidioc_streamoff, b'V', 19, c_int);
nix::ioctl_read!(vidioc_querycap, b'V', 0, v4l2::v4l2_capability);
nix::ioctl_readwrite!(vidioc_s_selection, b'V', 95, v4l2::v4l2_selection);

const RGA_DRIVER: &[u8] = b"rockchip-rga";
// 每个不同的 dmabuf fd 占一个固定索引：vb2 在同一个索引上再次收到同一个
// dma_buf 时会跳过 attach/map，只重填描述符表。4K 下每帧能省掉一次 12MB
// 的 dma_map_sg（实测 2.6~2.9ms -> 0.15ms）。
// 源（OUTPUT）队列多开：解码器的 fd 池有 9~12 个 buffer，每个 fd 固定一个
// 索引就能一直复用已建立的映射。
const SRC_BUFFERS: u32 = 16;
// 目标（CAPTURE）队列保持 2 个：GraphicBlock 的 fd 每次都可能变，多开槽位
// 只会让 vb2 在更多索引之间轮转，实测反而更慢。
const DST_BUFFERS: u32 = 2;
const BUF_FLAG_ERROR: u32 = 0x0000_0040;
// videodev2.h 里是普通宏，bindgen 不生成。
const SEL_TGT_CROP: u32 = 0x0000;
const SEL_TGT_COMPOSE: u32 = 0x0100;
// bindgen 把 C 枚举常量命名成 `<枚举名>_<常量名>`。
const BUF_TYPE_OUTPUT: u32 = v4l2::v4l2_buf_type_V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
const BUF_TYPE_CAPTURE: u32 = v4l2::v4l2_buf_type_V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
const MEMORY_DMABUF: u32 = v4l2::v4l2_memory_V4L2_MEMORY_DMABUF;
const FIELD_NONE: u32 = v4l2::v4l2_field_V4L2_FIELD_NONE;

/// bindgen 不展开 `v4l2_fourcc()` 这类函数式宏，这里自己算。
const fn fourcc(code: &[u8; 4]) -> u32 {
    code[0] as u32 | (code[1] as u32) << 8 | (code[2] as u32) << 16 | (code[3] as u32) << 24
}
const PIX_FMT_NV12: u32 = fourcc(b"NV12");
const PIX_FMT_NV21: u32 = fourcc(b"NV21");
// HEVC Main10：VDPU 输出的 packed 10bit 格式，RGA2 直接作为源读取。
const PIX_FMT_NV15: u32 = fourcc(b"NV15");
const PIX_FMT_YUV420: u32 = fourcc(b"YU12");
const PIX_FMT_YVU420: u32 = fourcc(b"YV12");

/// fd -> vb2 buffer 索引的轮转表。
struct SlotTable {
    slots: Vec<Option<RawFd>>,
    cursor: usize,
    /// 命中/未命中计数：命中说明同一个 fd 又被复用，vb2 会跳过 attach/map。
    hits: u64,
    misses: u64,
}

impl SlotTable {
    fn new(n: usize) -> Self {
        Self {
            slots: vec![None; n],
            cursor: 0,
            hits: 0,
            misses: 0,
        }
    }

    /// 同一个 fd 总拿到同一个索引；新 fd 优先用空槽，槽满则轮转替换。
    fn pick(&mut self, fd: RawFd) -> u32 {
        if let Some(i) = self.slots.iter().position(|s| *s == Some(fd)) {
            self.hits += 1;
            return i as u32;
        }
        self.misses += 1;
        let n = self.slots.len();
        for k in 0..n {
            let i = (self.cursor + k) % n;
            if self.slots[i].is_none() {
                self.slots[i] = Some(fd);
                self.cursor = (i + 1) % n;
                return i as u32;
            }
        }
        let i = self.cursor;
        self.slots[i] = Some(fd);
        self.cursor = (i + 1) % n;
        i as u32
    }
}

/// `blit()` 的分阶段累计耗时（纳秒）：
/// 0 = QBUF(OUTPUT)，1 = QBUF(CAPTURE)，2 = DQBUF(CAPTURE)（等硬件），
/// 3 = DQBUF(OUTPUT)（回收）。
pub const RGA_TIMING_SLOTS: usize = 4;

/// 一个已经配置好格式和队列的 RGA 会话。
pub struct Rga {
    file: File,
    /// 源的像素宽度（coded width），不是行字节数。
    src_width: u32,
    src_pitch: u32,
    /// 源格式高度（coded 高度，NV12 的 UV 偏移由它决定）。
    src_h: u32,
    dst_stride: u32,
    /// 目标格式高度（GraphicBlock 高度）。
    dst_h: u32,
    active_w: u32,
    active_h: u32,
    dst_sizeimage: u32,
    /// 目标色度平面顺序：true = V(Cr) 在低地址（Android YV12）。
    v_first: bool,
    /// 源是否按 NV21 解释（U/V 对调），用于自校准。
    src_nv21: bool,
    /// 源是否为 packed 10bit（NV15）。
    src_yuv10: bool,
    /// 各阶段累计耗时，见 `RGA_TIMING_SLOTS`。
    timing: [AtomicU64; RGA_TIMING_SLOTS],
    /// 各阶段单次最大值（用于定位偶发尖峰）。
    timing_max: [AtomicU64; RGA_TIMING_SLOTS],
    /// OUTPUT/CAPTURE 队列的 fd -> 索引表，用于复用已建立的 dmabuf 映射。
    src_slots: RefCell<SlotTable>,
    dst_slots: RefCell<SlotTable>,
}

fn open_rga_device() -> Option<File> {
    // 不绑定具体 videoN：按 driver 名查找。
    for index in 0..32 {
        let path = format!("/dev/video{index}");
        let Ok(file) = OpenOptions::new().read(true).write(true).open(&path) else {
            continue;
        };
        let mut cap: v4l2::v4l2_capability = unsafe { std::mem::zeroed() };
        if unsafe { vidioc_querycap(file.as_raw_fd(), &mut cap) }.is_err() {
            continue;
        }
        let end = cap.driver.iter().position(|&c| c == 0).unwrap_or(0);
        let driver: Vec<u8> = cap.driver[..end].iter().map(|&c| c as u8).collect();
        if driver.as_slice() == RGA_DRIVER {
            return Some(file);
        }
    }
    None
}

/// 设置单平面格式，返回驱动最终采用的 (bytesperline, sizeimage)。
fn set_fmt(
    fd: RawFd,
    buf_type: u32,
    fourcc: u32,
    width: u32,
    pitch: u32,
    height: u32,
) -> Result<(u32, u32), i32> {
    let mut fmt: v4l2::v4l2_format = unsafe { std::mem::zeroed() };
    fmt.type_ = buf_type;
    // SAFETY: type_ 已设为 mplane，访问 pix_mp 是合法的。
    unsafe {
        let pix = &mut fmt.fmt.pix_mp;
        pix.width = width;
        pix.height = height;
        pix.pixelformat = fourcc;
        pix.field = FIELD_NONE;
        pix.num_planes = 1;
        // NV15 和 NV12 的 Y+UV 总大小都可以用 pitch * height * 3/2；
        // 驱动的 try_fmt 会按 fourcc 和像素宽度重新计算，这里只是给出合法初值。
        pix.plane_fmt[0].bytesperline = pitch;
        pix.plane_fmt[0].sizeimage = pitch * height * 3 / 2;
    }
    unsafe { vidioc_s_fmt(fd, &mut fmt) }.map_err(|e| e as i32)?;
    // SAFETY: S_FMT 成功后驱动已填好 pix_mp。
    unsafe {
        let pix = &fmt.fmt.pix_mp;
        Ok((pix.plane_fmt[0].bytesperline, pix.plane_fmt[0].sizeimage))
    }
}

fn reqbufs(fd: RawFd, buf_type: u32, count: u32) -> Result<(), i32> {
    let mut req: v4l2::v4l2_requestbuffers = unsafe { std::mem::zeroed() };
    req.count = count;
    req.type_ = buf_type;
    req.memory = MEMORY_DMABUF;
    unsafe { vidioc_reqbufs(fd, &mut req) }.map_err(|e| e as i32)?;
    if req.count < 1 {
        return Err(-1);
    }
    Ok(())
}

/// 设置裁剪/合成区域。驱动用 CROP(OUTPUT) 表示源区域，
/// COMPOSE(CAPTURE) 表示目标区域；两者都设成可见尺寸即可做 1:1 搬运。
fn set_selection(fd: RawFd, buf_type: u32, target: u32, w: u32, h: u32) -> Result<(), i32> {
    let mut sel: v4l2::v4l2_selection = unsafe { std::mem::zeroed() };
    sel.type_ = buf_type;
    sel.target = target;
    sel.r.left = 0;
    sel.r.top = 0;
    sel.r.width = w;
    sel.r.height = h;
    unsafe { vidioc_s_selection(fd, &mut sel) }.map_err(|e| e as i32)?;
    Ok(())
}

impl Rga {
    /// 按当前几何配置一份 RGA 会话。几何变化时调用方应重新创建。
    pub fn new(
        src_width: u32,
        src_pitch: u32,
        src_h: u32,
        dst_stride: u32,
        dst_h: u32,
        active_w: u32,
        active_h: u32,
        v_first: bool,
        src_nv21: bool,
        src_yuv10: bool,
    ) -> Result<Self, i32> {
        // 错误码：阶段 * 100 + errno，便于日志定位失败步骤。
        let file = open_rga_device().ok_or(101)?;
        let fd = file.as_raw_fd();

        // 源缓冲：8bit 是 NV12（U,V 交错，自校准失败时改 NV21）；
        // Main10 是 packed 10bit 的 NV15，RGA2 硬件解包后输出 8bit。
        let src_fourcc = if src_yuv10 {
            PIX_FMT_NV15
        } else if src_nv21 {
            PIX_FMT_NV21
        } else {
            PIX_FMT_NV12
        };
        let (got_src_pitch, _src_size) =
            set_fmt(fd, BUF_TYPE_OUTPUT, src_fourcc, src_width, src_pitch, src_h)
                .map_err(|e| 200 + e)?;
        // 目标 V-first（Android YV12）用 YVU420；U-first 用 YUV420。
        // 驱动侧保证单平面 YVU420 的 plane1 是 Cr（见 patches/kernel/rga）。
        let dst_fourcc = if v_first {
            PIX_FMT_YVU420
        } else {
            PIX_FMT_YUV420
        };
        let (got_dst_stride, dst_sizeimage) = set_fmt(
            fd,
            BUF_TYPE_CAPTURE,
            dst_fourcc,
            dst_stride,
            dst_stride,
            dst_h,
        )
        .map_err(|e| 300 + e)?;
        // 驱动可能调整 stride（例如对齐），必须与我们算出来的偏移一致。
        if got_src_pitch != src_pitch || got_dst_stride != dst_stride {
            return Err(400);
        }
        // 只搬运可见区域：coded 高度通常比显示高度大（1080p 是 1088，
        // 4K HEVC 是 2176），直接搬整块会写穿 GraphicBlock。
        set_selection(fd, BUF_TYPE_OUTPUT, SEL_TGT_CROP, active_w, active_h)
            .map_err(|e| 500 + e)?;
        set_selection(fd, BUF_TYPE_CAPTURE, SEL_TGT_COMPOSE, active_w, active_h)
            .map_err(|e| 600 + e)?;

        reqbufs(fd, BUF_TYPE_OUTPUT, SRC_BUFFERS).map_err(|e| 700 + e)?;
        reqbufs(fd, BUF_TYPE_CAPTURE, DST_BUFFERS).map_err(|e| 800 + e)?;

        let mut on = BUF_TYPE_OUTPUT as c_int;
        unsafe { vidioc_streamon(fd, &on) }.map_err(|_| 901)?;
        let mut on = BUF_TYPE_CAPTURE as c_int;
        if unsafe { vidioc_streamon(fd, &on) }.is_err() {
            let mut off = BUF_TYPE_OUTPUT as c_int;
            let _ = unsafe { vidioc_streamoff(fd, &off) };
            return Err(902);
        }

        Ok(Self {
            file,
            src_width,
            src_pitch,
            src_h,
            dst_stride,
            dst_h,
            active_w,
            active_h,
            dst_sizeimage,
            v_first,
            src_nv21,
            src_yuv10,
            timing: [
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
            ],
            timing_max: [
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
            ],
            src_slots: RefCell::new(SlotTable::new(SRC_BUFFERS as usize)),
            dst_slots: RefCell::new(SlotTable::new(DST_BUFFERS as usize)),
        })
    }

    pub fn matches(
        &self,
        src_width: u32,
        src_pitch: u32,
        src_h: u32,
        dst_stride: u32,
        dst_h: u32,
        active_w: u32,
        active_h: u32,
        v_first: bool,
        src_nv21: bool,
        src_yuv10: bool,
    ) -> bool {
        self.src_width == src_width
            && self.src_pitch == src_pitch
            && self.src_h == src_h
            && self.dst_stride == dst_stride
            && self.dst_h == dst_h
            && self.active_w == active_w
            && self.active_h == active_h
            && self.v_first == v_first
            && self.src_nv21 == src_nv21
            && self.src_yuv10 == src_yuv10
    }

    /// 一次 NV12/NV15 -> YV12 的硬件搬运。两个 fd 都按整块 dmabuf 导入。
    ///
    /// 阻塞到 CAPTURE 出队（即硬件完成）。
    pub fn blit(&self, src_fd: RawFd, src_len: u32, dst_fd: RawFd) -> Result<(), i32> {
        let fd = self.file.as_raw_fd();
        let mut t = Instant::now();

        let src_idx = self.src_slots.borrow_mut().pick(src_fd);
        let dst_idx = self.dst_slots.borrow_mut().pick(dst_fd);

        let mut src_plane: v4l2::v4l2_plane = unsafe { std::mem::zeroed() };
        unsafe { src_plane.m.fd = src_fd };
        src_plane.length = src_len;
        src_plane.bytesused = src_len;
        let mut src_buf: v4l2::v4l2_buffer = unsafe { std::mem::zeroed() };
        src_buf.type_ = BUF_TYPE_OUTPUT;
        src_buf.memory = MEMORY_DMABUF;
        src_buf.index = src_idx;
        src_buf.length = 1;
        unsafe {
            src_buf.m.planes = &mut src_plane;
            vidioc_qbuf(fd, &mut src_buf).map_err(|e| 1000 + e as i32)?;
        }
        self.add_timing(0, t);
        t = Instant::now();

        let mut dst_plane: v4l2::v4l2_plane = unsafe { std::mem::zeroed() };
        unsafe { dst_plane.m.fd = dst_fd };
        dst_plane.length = self.dst_sizeimage;
        let mut dst_buf: v4l2::v4l2_buffer = unsafe { std::mem::zeroed() };
        dst_buf.type_ = BUF_TYPE_CAPTURE;
        dst_buf.memory = MEMORY_DMABUF;
        dst_buf.index = dst_idx;
        dst_buf.length = 1;
        dst_buf.field = FIELD_NONE;
        unsafe {
            dst_buf.m.planes = &mut dst_plane;
            vidioc_qbuf(fd, &mut dst_buf).map_err(|e| 1100 + e as i32)?;
        }
        self.add_timing(1, t);
        t = Instant::now();

        // 等硬件完成：DQBUF(CAPTURE) 阻塞返回。
        let mut out_plane: v4l2::v4l2_plane = unsafe { std::mem::zeroed() };
        let mut out: v4l2::v4l2_buffer = unsafe { std::mem::zeroed() };
        out.type_ = BUF_TYPE_CAPTURE;
        out.memory = MEMORY_DMABUF;
        out.length = 1;
        unsafe {
            out.m.planes = &mut out_plane;
            vidioc_dqbuf(fd, &mut out).map_err(|e| 1200 + e as i32)?;
        }
        self.add_timing(2, t);
        t = Instant::now();
        if out.flags & BUF_FLAG_ERROR != 0 {
            return Err(1004);
        }

        // 回收 OUTPUT 侧的 buffer，保持队列干净。
        let mut back_plane: v4l2::v4l2_plane = unsafe { std::mem::zeroed() };
        let mut back: v4l2::v4l2_buffer = unsafe { std::mem::zeroed() };
        back.type_ = BUF_TYPE_OUTPUT;
        back.memory = MEMORY_DMABUF;
        back.length = 1;
        unsafe {
            back.m.planes = &mut back_plane;
            vidioc_dqbuf(fd, &mut back).map_err(|e| 1400 + e as i32)?;
        }
        self.add_timing(3, t);

        Ok(())
    }

    fn add_timing(&self, slot: usize, since: Instant) {
        let ns = since.elapsed().as_nanos() as u64;
        self.timing[slot].fetch_add(ns, Ordering::Relaxed);
        let mut cur = self.timing_max[slot].load(Ordering::Relaxed);
        while cur < ns
            && self.timing_max[slot]
                .compare_exchange_weak(cur, ns, Ordering::Relaxed, Ordering::Relaxed)
                .is_err()
        {}
    }

    /// 读取并清零各阶段累计耗时（纳秒）。
    pub fn take_timing(&self, out: &mut [u64; RGA_TIMING_SLOTS]) {
        for (i, slot) in self.timing.iter().enumerate() {
            out[i] = slot.swap(0, Ordering::Relaxed);
        }
    }

    /// 读取并清零各阶段单次最大耗时（纳秒）。
    pub fn take_timing_max(&self, out: &mut [u64; RGA_TIMING_SLOTS]) {
        for (i, slot) in self.timing_max.iter().enumerate() {
            out[i] = slot.swap(0, Ordering::Relaxed);
        }
    }

    /// 读取并清零 fd 槽位的命中/未命中计数：[src_hit, src_miss, dst_hit, dst_miss]。
    pub fn take_slot_stats(&self, out: &mut [u64; 4]) {
        let mut src = self.src_slots.borrow_mut();
        out[0] = std::mem::take(&mut src.hits);
        out[1] = std::mem::take(&mut src.misses);
        drop(src);
        let mut dst = self.dst_slots.borrow_mut();
        out[2] = std::mem::take(&mut dst.hits);
        out[3] = std::mem::take(&mut dst.misses);
    }
}

impl Drop for Rga {
    fn drop(&mut self) {
        let fd = self.file.as_raw_fd();
        let mut off = BUF_TYPE_CAPTURE as c_int;
        let _ = unsafe { vidioc_streamoff(fd, &off) };
        let mut off = BUF_TYPE_OUTPUT as c_int;
        let _ = unsafe { vidioc_streamoff(fd, &off) };
    }
}
