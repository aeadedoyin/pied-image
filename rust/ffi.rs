//! Mirrors `src/pied.h`. `struct_sizes_match` in the tests guards the layout.

use std::ffi::{c_char, c_int, c_void};

#[repr(C)]
pub struct Image {
    pub width: u32,
    pub height: u32,
    pub channels: u32,
    pub depth: u32,
    pub pixels: *mut u8,
    pub icc: *mut u8,
    pub icc_len: usize,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Options {
    pub quality: c_int,
    pub effort: c_int,
    pub threads: c_int,
    pub lossless: c_int,
    pub strip: c_int,
    pub progressive: c_int,
    pub subsample: c_int,
    pub palette: c_int,
}

#[repr(C)]
#[derive(Default)]
pub struct Info {
    pub format: c_int,
    pub width: u32,
    pub height: u32,
    pub channels: u32,
    pub depth: u32,
    pub pages: u32,
    pub has_alpha: c_int,
    pub has_icc: c_int,
    pub orientation: c_int,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Rect {
    pub x: u32,
    pub y: u32,
    pub width: u32,
    pub height: u32,
}

#[repr(C)]
pub struct Overlay {
    pub data: *const u8,
    pub len: usize,
    pub image: *const Image,
    pub opacity: f64,
    pub gravity: c_int,
    pub placed: c_int,
    pub left: i32,
    pub top: i32,
    pub centers: *const f64,
    pub ncenters: u32,
    pub width: f64,
    pub height: f64,
    pub rotate: f64,
}

#[repr(C)]
#[derive(Clone)]
pub struct Ops {
    pub auto_orient: c_int,
    pub crop: Rect,
    pub width: u32,
    pub height: u32,
    pub fit: c_int,
    pub gravity: c_int,
    pub kernel: c_int,
    pub no_enlarge: c_int,
    pub no_reduce: c_int,
    pub background: [u8; 4],
    pub extract: Rect,
    pub overlays: *const Overlay,
    pub noverlays: u32,
    pub alpha: c_int,
    pub rgb8: c_int,
    pub keep_icc: c_int,
    pub strict: c_int,
    pub threads: c_int,
    pub max_pixels: u64,
}

#[repr(C)]
pub struct Text {
    pub text: *const c_char,
    pub font: *const u8,
    pub font_len: usize,
    pub family: *const c_char,
    pub bold: c_int,
    pub size: f64,
    pub color: [u8; 4],
}

extern "C" {
    pub fn malloc(n: usize) -> *mut c_void;
    pub fn pd_free(p: *mut c_void);
    pub fn pd_image_free(img: *mut Image);
    pub fn pd_detect(data: *const u8, len: usize) -> c_int;
    pub fn pd_probe(data: *const u8, len: usize, out: *mut Info) -> c_int;
    pub fn pd_decode(data: *const u8, len: usize, out: *mut Image) -> c_int;
    pub fn pd_encode(
        img: *const Image,
        fmt: c_int,
        opt: *const Options,
        out: *mut *mut u8,
        len: *mut usize,
    ) -> c_int;
    pub fn pd_optimize(
        data: *const u8,
        len: usize,
        opt: *const Options,
        out: *mut *mut u8,
        out_len: *mut usize,
    ) -> c_int;
    pub fn pd_convert(
        data: *const u8,
        len: usize,
        fmt: c_int,
        opt: *const Options,
        out: *mut *mut u8,
        out_len: *mut usize,
    ) -> c_int;
    pub fn pd_render(data: *const u8, len: usize, ops: *const Ops, out: *mut Image) -> c_int;
    pub fn pd_render_image(img: *const Image, ops: *const Ops, out: *mut Image) -> c_int;
    pub fn pd_draw_text(text: *const Text, out: *mut Image) -> c_int;
    pub fn pd_set_concurrency(threads: c_int);
    #[cfg(test)]
    pub fn pd_struct_size(which: c_int) -> usize;
}
