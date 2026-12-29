//! Image decoding, resizing, compositing and encoding, with no dependencies.
//!
//! ```no_run
//! use pied::{Fit, Format, Options, Render};
//!
//! let photo = std::fs::read("photo.heic")?;
//! let out = Render::new()
//!     .size(1600, 1600)
//!     .fit(Fit::Inside)
//!     .without_enlargement()
//!     .encode(&photo, Format::Webp, &Options::new().quality(80))?;
//! std::fs::write("photo.webp", &out.data)?;
//! # Ok::<(), Box<dyn std::error::Error>>(())
//! ```
//!
//! Calls block and use several threads. From async code, run them inside
//! `spawn_blocking` and cap the threads once with [`set_concurrency`].

mod ffi;

use std::ffi::{c_int, CString};
use std::ops::Deref;
use std::{fmt, ptr, slice};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Error {
    NoMemory,
    /// The data is damaged or cut short.
    Corrupt,
    /// The format, or a feature of it, cannot be read or written.
    Unsupported,
    InvalidArgument,
    /// A file, such as a system font, could not be read.
    Io,
    /// The image is larger than allowed.
    TooLarge,
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Error::NoMemory => "out of memory",
            Error::Corrupt => "corrupt or truncated image",
            Error::Unsupported => "unsupported image format or feature",
            Error::InvalidArgument => "invalid argument",
            Error::Io => "cannot read a file or find a usable font",
            Error::TooLarge => "image exceeds the size limit",
        })
    }
}

impl std::error::Error for Error {}

pub type Result<T> = std::result::Result<T, Error>;

fn check(code: c_int) -> Result<()> {
    Err(match code {
        0 => return Ok(()),
        -1 => Error::NoMemory,
        -2 => Error::Corrupt,
        -3 => Error::Unsupported,
        -5 => Error::Io,
        -6 => Error::TooLarge,
        _ => Error::InvalidArgument,
    })
}

macro_rules! c_enum {
    ($(#[$m:meta])* $name:ident { $($(#[$v:meta])* $var:ident = $n:expr),* $(,)? }) => {
        $(#[$m])*
        #[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
        #[repr(i32)]
        pub enum $name { $($(#[$v])* $var = $n),* }
    };
}

c_enum!(#[non_exhaustive] Format {
    Png = 1, Jpeg = 2, Gif = 3, Bmp = 4, Tga = 5, Pnm = 6, Qoi = 7, Webp = 8,
    Tiff = 9, Pied = 10, Ico = 11,
    /// Decode only.
    Heic = 12,
    Avif = 13, Icns = 14,
    /// Decode only.
    Jxl = 15,
    /// Decode only.
    Svg = 16,
});

impl Format {
    const ALL: [Format; 16] = [
        Format::Png, Format::Jpeg, Format::Gif, Format::Bmp, Format::Tga,
        Format::Pnm, Format::Qoi, Format::Webp, Format::Tiff, Format::Pied,
        Format::Ico, Format::Heic, Format::Avif, Format::Icns, Format::Jxl,
        Format::Svg,
    ];

    fn from_c(v: c_int) -> Option<Format> {
        Self::ALL.into_iter().find(|f| *f as c_int == v)
    }

    pub fn mime(self) -> &'static str {
        match self {
            Format::Png => "image/png",
            Format::Jpeg => "image/jpeg",
            Format::Gif => "image/gif",
            Format::Bmp => "image/bmp",
            Format::Tga => "image/x-tga",
            Format::Pnm => "image/x-portable-anymap",
            Format::Qoi => "image/qoi",
            Format::Webp => "image/webp",
            Format::Tiff => "image/tiff",
            Format::Pied => "image/x-pied",
            Format::Ico => "image/x-icon",
            Format::Heic => "image/heic",
            Format::Avif => "image/avif",
            Format::Icns => "image/icns",
            Format::Jxl => "image/jxl",
            Format::Svg => "image/svg+xml",
        }
    }
}

c_enum!(
    /// How an image fills the requested box.
    Fit {
    /// Fill the box and crop the overflow.
    Cover = 0,
    /// Fit in the box and pad with the background.
    Contain = 1,
    /// Stretch to the box.
    Fill = 2,
    /// Largest size within the box.
    Inside = 3,
    /// Smallest size covering the box.
    Outside = 4,
});

c_enum!(Gravity {
    Center = 0, North = 1, NorthEast = 2, East = 3, SouthEast = 4, South = 5,
    SouthWest = 6, West = 7, NorthWest = 8,
});

c_enum!(Kernel {
    Lanczos3 = 0, Lanczos2 = 1, Mitchell = 2, Cubic = 3, Linear = 4, Nearest = 5,
});

c_enum!(Subsample { S444 = 444, S422 = 422, S420 = 420 });

/// Encoded bytes, owned by the C library and freed on drop.
pub struct Buffer {
    ptr: *mut u8,
    len: usize,
}

// SAFETY: the buffer is uniquely owned heap memory with no thread affinity.
unsafe impl Send for Buffer {}
unsafe impl Sync for Buffer {}

impl Deref for Buffer {
    type Target = [u8];
    fn deref(&self) -> &[u8] {
        if self.ptr.is_null() {
            return &[];
        }
        // SAFETY: ptr holds len initialized bytes until drop.
        unsafe { slice::from_raw_parts(self.ptr, self.len) }
    }
}

impl AsRef<[u8]> for Buffer {
    fn as_ref(&self) -> &[u8] {
        self
    }
}

impl fmt::Debug for Buffer {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "Buffer({} bytes)", self.len)
    }
}

impl Drop for Buffer {
    fn drop(&mut self) {
        // SAFETY: allocated by the C library and freed exactly once.
        unsafe { ffi::pd_free(self.ptr.cast()) }
    }
}

fn take_buffer(f: impl FnOnce(*mut *mut u8, *mut usize) -> c_int) -> Result<Buffer> {
    let mut buf = Buffer { ptr: ptr::null_mut(), len: 0 };
    check(f(&mut buf.ptr, &mut buf.len))?;
    Ok(buf)
}

/// Decoded pixels: interleaved samples in tightly packed rows.
pub struct Image(ffi::Image);

// SAFETY: the pixels are uniquely owned heap memory with no thread affinity.
unsafe impl Send for Image {}
unsafe impl Sync for Image {}

impl Image {
    const EMPTY: ffi::Image = ffi::Image {
        width: 0,
        height: 0,
        channels: 0,
        depth: 0,
        pixels: ptr::null_mut(),
        icc: ptr::null_mut(),
        icc_len: 0,
    };

    fn take(f: impl FnOnce(*mut ffi::Image) -> c_int) -> Result<Image> {
        let mut img = Image(Self::EMPTY);
        check(f(&mut img.0))?;
        Ok(img)
    }

    /// Copies 8-bit samples; `pixels` must be `width * height * channels` long.
    pub fn from_pixels(width: u32, height: u32, channels: u32, pixels: &[u8]) -> Result<Image> {
        let want = u64::from(width) * u64::from(height) * u64::from(channels.min(5));
        if want == 0 || !(1..=4).contains(&channels) || want != pixels.len() as u64 {
            return Err(Error::InvalidArgument);
        }
        // SAFETY: the C side frees pixels with free(), so malloc must own them.
        unsafe {
            let p = ffi::malloc(pixels.len()).cast::<u8>();
            if p.is_null() {
                return Err(Error::NoMemory);
            }
            ptr::copy_nonoverlapping(pixels.as_ptr(), p, pixels.len());
            Ok(Image(ffi::Image { width, height, channels, depth: 8, pixels: p, ..Self::EMPTY }))
        }
    }

    pub fn width(&self) -> u32 {
        self.0.width
    }

    pub fn height(&self) -> u32 {
        self.0.height
    }

    /// 1 gray, 2 gray and alpha, 3 RGB, 4 RGBA.
    pub fn channels(&self) -> u32 {
        self.0.channels
    }

    /// 8, or 16 for native-endian `u16` samples.
    pub fn depth(&self) -> u32 {
        self.0.depth
    }

    pub fn pixels(&self) -> &[u8] {
        let i = &self.0;
        let n = i.width as usize * i.height as usize * i.channels as usize;
        // SAFETY: a constructed Image always holds this many bytes.
        unsafe { slice::from_raw_parts(i.pixels, n * (i.depth as usize / 8)) }
    }

    pub fn encode(&self, format: Format, options: &Options) -> Result<Buffer> {
        // SAFETY: self and options outlive the call.
        take_buffer(|p, n| unsafe { ffi::pd_encode(&self.0, format as c_int, &options.0, p, n) })
    }
}

impl fmt::Debug for Image {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let i = &self.0;
        write!(f, "Image({}x{}x{}, {}-bit)", i.width, i.height, i.channels, i.depth)
    }
}

impl Drop for Image {
    fn drop(&mut self) {
        // SAFETY: owned by self; pd_image_free accepts null members.
        unsafe { ffi::pd_image_free(&mut self.0) }
    }
}

/// Encoder settings. Quality 80 and effort 4 unless changed.
#[derive(Clone)]
pub struct Options(ffi::Options);

impl Default for Options {
    fn default() -> Self {
        Self::new()
    }
}

impl Options {
    pub fn new() -> Options {
        Options(ffi::Options {
            quality: 80,
            effort: 4,
            threads: 0,
            lossless: 0,
            strip: 0,
            progressive: 0,
            subsample: 0,
            palette: 0,
        })
    }

    /// 1 to 100, for lossy formats.
    pub fn quality(mut self, q: u8) -> Self {
        self.0.quality = q.clamp(1, 100).into();
        self
    }

    /// 0 (fastest) to 9 (smallest).
    pub fn effort(mut self, e: u8) -> Self {
        self.0.effort = e.min(9).into();
        self
    }

    /// 0 uses every core allowed by [`set_concurrency`].
    pub fn threads(mut self, n: u16) -> Self {
        self.0.threads = n.into();
        self
    }

    /// WebP and AVIF only.
    pub fn lossless(mut self, on: bool) -> Self {
        self.0.lossless = on.into();
        self
    }

    /// Drops the color profile and other metadata.
    pub fn strip(mut self, on: bool) -> Self {
        self.0.strip = on.into();
        self
    }

    /// JPEG only; on by default.
    pub fn progressive(mut self, on: bool) -> Self {
        self.0.progressive = if on { 1 } else { -1 };
        self
    }

    /// JPEG and AVIF chroma resolution.
    pub fn subsample(mut self, s: Subsample) -> Self {
        self.0.subsample = s as c_int;
        self
    }

    /// PNG only: reduce to at most this many colors, for much smaller files.
    pub fn palette(mut self, colors: u16) -> Self {
        self.0.palette = colors.clamp(2, 256).into();
        self
    }
}

/// What a file's header says, read without decoding pixels.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Info {
    pub format: Format,
    /// As stored; see [`Info::oriented_size`].
    pub width: u32,
    pub height: u32,
    pub channels: u32,
    pub depth: u32,
    /// Animation frames or TIFF pages, at least 1.
    pub pages: u32,
    pub has_alpha: bool,
    pub has_icc: bool,
    /// EXIF orientation, 1 to 8.
    pub orientation: u8,
}

impl Info {
    /// Width and height as displayed.
    pub fn oriented_size(&self) -> (u32, u32) {
        if self.orientation >= 5 {
            (self.height, self.width)
        } else {
            (self.width, self.height)
        }
    }
}

pub fn detect(data: &[u8]) -> Option<Format> {
    // SAFETY: data is a valid slice for the call.
    Format::from_c(unsafe { ffi::pd_detect(data.as_ptr(), data.len()) })
}

pub fn probe(data: &[u8]) -> Result<Info> {
    let mut i = ffi::Info::default();
    // SAFETY: data and i are valid for the call.
    check(unsafe { ffi::pd_probe(data.as_ptr(), data.len(), &mut i) })?;
    Ok(Info {
        format: Format::from_c(i.format).ok_or(Error::Unsupported)?,
        width: i.width,
        height: i.height,
        channels: i.channels,
        depth: i.depth,
        pages: i.pages,
        has_alpha: i.has_alpha != 0,
        has_icc: i.has_icc != 0,
        orientation: i.orientation as u8,
    })
}

/// Decodes as stored: no orientation, color conversion or size limit.
/// For uploads use [`Render`].
pub fn decode(data: &[u8]) -> Result<Image> {
    // SAFETY: data is a valid slice for the call.
    Image::take(|o| unsafe { ffi::pd_decode(data.as_ptr(), data.len(), o) })
}

/// Lossless recompression in the same format, never larger than the input.
pub fn optimize(data: &[u8], options: &Options) -> Result<Buffer> {
    // SAFETY: data and options are valid for the call.
    take_buffer(|p, n| unsafe { ffi::pd_optimize(data.as_ptr(), data.len(), &options.0, p, n) })
}

/// Re-encodes as stored, keeping every frame between GIF, WebP and APNG.
pub fn convert(data: &[u8], format: Format, options: &Options) -> Result<Buffer> {
    // SAFETY: data and options are valid for the call.
    take_buffer(|p, n| unsafe {
        ffi::pd_convert(data.as_ptr(), data.len(), format as c_int, &options.0, p, n)
    })
}

/// Caps threads per call for the whole process; 0 means every core.
pub fn set_concurrency(threads: u16) {
    // SAFETY: stores one atomic integer.
    unsafe { ffi::pd_set_concurrency(threads.into()) }
}

/// An image to read: encoded bytes or decoded pixels.
#[derive(Clone, Copy)]
pub enum Input<'a> {
    Bytes(&'a [u8]),
    Image(&'a Image),
}

impl<'a, T: AsRef<[u8]> + ?Sized> From<&'a T> for Input<'a> {
    fn from(b: &'a T) -> Self {
        Input::Bytes(b.as_ref())
    }
}

impl<'a> From<&'a Image> for Input<'a> {
    fn from(i: &'a Image) -> Self {
        Input::Image(i)
    }
}

enum Place {
    Gravity(Gravity),
    At(i32, i32),
    Stamp { centers: Vec<f64>, width: f64, height: f64, rotate: f64 },
}

/// Something drawn over the frame, such as a watermark.
pub struct Overlay<'a> {
    input: Input<'a>,
    opacity: f64,
    place: Place,
}

impl<'a> Overlay<'a> {
    /// Centered and opaque until told otherwise.
    pub fn new(input: impl Into<Input<'a>>) -> Self {
        Overlay { input: input.into(), opacity: 1.0, place: Place::Gravity(Gravity::Center) }
    }

    pub fn opacity(mut self, o: f64) -> Self {
        self.opacity = o;
        self
    }

    pub fn gravity(mut self, g: Gravity) -> Self {
        self.place = Place::Gravity(g);
        self
    }

    /// Top-left corner in frame pixels; may lie outside the frame.
    pub fn at(mut self, left: i32, top: i32) -> Self {
        self.place = Place::At(left, top);
        self
    }

    /// Scales to `width` x `height`, turns clockwise by `rotate` degrees and
    /// draws one copy around each `(x, y)` center.
    pub fn stamp(mut self, centers: &[(f64, f64)], width: f64, height: f64, rotate: f64) -> Self {
        let centers = centers.iter().flat_map(|c| [c.0, c.1]).collect();
        self.place = Place::Stamp { centers, width, height, rotate };
        self
    }

    fn to_c(&self) -> ffi::Overlay {
        let mut o = ffi::Overlay {
            data: ptr::null(),
            len: 0,
            image: ptr::null(),
            opacity: self.opacity,
            gravity: 0,
            placed: 0,
            left: 0,
            top: 0,
            centers: ptr::null(),
            ncenters: 0,
            width: 0.0,
            height: 0.0,
            rotate: 0.0,
        };
        match self.input {
            Input::Bytes(b) => (o.data, o.len) = (b.as_ptr(), b.len()),
            Input::Image(i) => o.image = &i.0,
        }
        match &self.place {
            Place::Gravity(g) => o.gravity = *g as c_int,
            Place::At(l, t) => (o.placed, o.left, o.top) = (1, *l, *t),
            Place::Stamp { centers, width, height, rotate } => {
                o.centers = centers.as_ptr();
                o.ncenters = (centers.len() / 2) as u32;
                (o.width, o.height, o.rotate) = (*width, *height, *rotate);
            }
        }
        o
    }

    /// A stamp with no centers draws nothing.
    fn is_empty(&self) -> bool {
        matches!(&self.place, Place::Stamp { centers, .. } if centers.is_empty())
    }
}

/// An encoded result and the size it came out at.
#[derive(Debug)]
pub struct Encoded {
    pub data: Buffer,
    pub width: u32,
    pub height: u32,
}

/// Turns an image upright, crops, resizes, draws overlays and converts to
/// sRGB, in that order. Reusable for any number of inputs.
pub struct Render<'a> {
    ops: ffi::Ops,
    overlays: Vec<Overlay<'a>>,
}

// SAFETY: ops.overlays stays null here; only `run` points it at a local.
unsafe impl Send for Render<'_> {}
unsafe impl Sync for Render<'_> {}

impl Default for Render<'_> {
    fn default() -> Self {
        Self::new()
    }
}

impl<'a> Render<'a> {
    pub fn new() -> Self {
        Render {
            ops: ffi::Ops {
                auto_orient: 1,
                crop: ffi::Rect::default(),
                width: 0,
                height: 0,
                fit: 0,
                gravity: 0,
                kernel: 0,
                no_enlarge: 0,
                no_reduce: 0,
                background: [0, 0, 0, 255],
                extract: ffi::Rect::default(),
                overlays: ptr::null(),
                noverlays: 0,
                alpha: 0,
                rgb8: 0,
                keep_icc: 0,
                strict: 1,
                threads: 0,
                max_pixels: 0,
            },
            overlays: Vec::new(),
        }
    }

    /// Whether EXIF orientation is applied; on by default.
    pub fn auto_orient(mut self, on: bool) -> Self {
        self.ops.auto_orient = on.into();
        self
    }

    /// Crop before resizing.
    pub fn crop(mut self, x: u32, y: u32, width: u32, height: u32) -> Self {
        self.ops.crop = ffi::Rect { x, y, width, height };
        self
    }

    pub fn size(mut self, width: u32, height: u32) -> Self {
        (self.ops.width, self.ops.height) = (width, height);
        self
    }

    /// Height follows the aspect ratio.
    pub fn width(mut self, width: u32) -> Self {
        self.ops.width = width;
        self
    }

    /// Width follows the aspect ratio.
    pub fn height(mut self, height: u32) -> Self {
        self.ops.height = height;
        self
    }

    pub fn fit(mut self, fit: Fit) -> Self {
        self.ops.fit = fit as c_int;
        self
    }

    /// Which part survives a cover crop, or where contain places the image.
    pub fn gravity(mut self, g: Gravity) -> Self {
        self.ops.gravity = g as c_int;
        self
    }

    pub fn kernel(mut self, k: Kernel) -> Self {
        self.ops.kernel = k as c_int;
        self
    }

    pub fn without_enlargement(mut self) -> Self {
        self.ops.no_enlarge = 1;
        self
    }

    /// Fill for [`Fit::Contain`], as RGBA.
    pub fn background(mut self, rgba: [u8; 4]) -> Self {
        self.ops.background = rgba;
        self
    }

    /// Crop after resizing.
    pub fn extract(mut self, x: u32, y: u32, width: u32, height: u32) -> Self {
        self.ops.extract = ffi::Rect { x, y, width, height };
        self
    }

    /// Drawn in the order added.
    pub fn overlay(mut self, o: Overlay<'a>) -> Self {
        self.overlays.push(o);
        self
    }

    pub fn add_alpha(mut self) -> Self {
        self.ops.alpha = 1;
        self
    }

    pub fn drop_alpha(mut self) -> Self {
        self.ops.alpha = 2;
        self
    }

    /// Always return 8-bit RGB or RGBA, even for gray or 16-bit input.
    pub fn rgb8(mut self) -> Self {
        self.ops.rgb8 = 1;
        self
    }

    /// Keep the original colors and profile instead of converting to sRGB.
    pub fn keep_icc(mut self) -> Self {
        self.ops.keep_icc = 1;
        self
    }

    /// Accept JPEGs that were cut short; the missing part comes out gray.
    pub fn allow_truncated(mut self) -> Self {
        self.ops.strict = 0;
        self
    }

    /// Reject inputs with more pixels than this before decoding them.
    pub fn max_pixels(mut self, n: u64) -> Self {
        self.ops.max_pixels = n;
        self
    }

    pub fn threads(mut self, n: u16) -> Self {
        self.ops.threads = n.into();
        self
    }

    pub fn run<'b>(&self, input: impl Into<Input<'b>>) -> Result<Image> {
        let overlays: Vec<ffi::Overlay> =
            self.overlays.iter().filter(|o| !o.is_empty()).map(Overlay::to_c).collect();
        let mut ops = self.ops.clone();
        ops.overlays = overlays.as_ptr();
        ops.noverlays = overlays.len() as u32;
        // SAFETY: the input, ops and everything overlays point at outlive this.
        Image::take(|out| unsafe {
            match input.into() {
                Input::Bytes(b) => ffi::pd_render(b.as_ptr(), b.len(), &ops, out),
                Input::Image(i) => ffi::pd_render_image(&i.0, &ops, out),
            }
        })
    }

    pub fn encode<'b>(
        &self,
        input: impl Into<Input<'b>>,
        format: Format,
        options: &Options,
    ) -> Result<Encoded> {
        let img = self.run(input)?;
        let data = img.encode(format, options)?;
        Ok(Encoded { data, width: img.width(), height: img.height() })
    }
}

/// One line of text, drawn with a system font unless given one.
/// `PIED_FONT` and `PIED_FONT_BOLD` name a font file to prefer.
#[derive(Clone)]
pub struct Text<'a> {
    text: &'a str,
    font: Option<&'a [u8]>,
    family: &'a str,
    bold: bool,
    size: f64,
    color: [u8; 4],
}

impl<'a> Text<'a> {
    /// White, bold, 64 pixels per em.
    pub fn new(text: &'a str) -> Self {
        Text { text, font: None, family: "sans", bold: true, size: 64.0, color: [255; 4] }
    }

    /// TrueType font file contents.
    pub fn font(mut self, ttf: &'a [u8]) -> Self {
        self.font = Some(ttf);
        self
    }

    /// `sans`, `serif` or `mono`.
    pub fn family(mut self, f: &'a str) -> Self {
        self.family = f;
        self
    }

    pub fn bold(mut self, on: bool) -> Self {
        self.bold = on;
        self
    }

    pub fn size(mut self, px: f64) -> Self {
        self.size = px;
        self
    }

    pub fn color(mut self, rgba: [u8; 4]) -> Self {
        self.color = rgba;
        self
    }

    /// RGBA, cropped to the drawn ink.
    pub fn draw(&self) -> Result<Image> {
        let text = CString::new(self.text).map_err(|_| Error::InvalidArgument)?;
        let family = CString::new(self.family).map_err(|_| Error::InvalidArgument)?;
        let t = ffi::Text {
            text: text.as_ptr(),
            font: self.font.map_or(ptr::null(), <[u8]>::as_ptr),
            font_len: self.font.map_or(0, <[u8]>::len),
            family: family.as_ptr(),
            bold: self.bold.into(),
            size: self.size,
            color: self.color,
        };
        // SAFETY: every pointer in t refers to a local that outlives the call.
        Image::take(|o| unsafe { ffi::pd_draw_text(&t, o) })
    }
}

#[cfg(test)]
mod tests {
    use super::ffi;
    use std::mem::size_of;

    #[test]
    fn struct_sizes_match() {
        let ours = [
            size_of::<ffi::Image>(),
            size_of::<ffi::Options>(),
            size_of::<ffi::Info>(),
            size_of::<ffi::Overlay>(),
            size_of::<ffi::Ops>(),
            size_of::<ffi::Text>(),
        ];
        for (i, n) in ours.into_iter().enumerate() {
            // SAFETY: takes an index and returns a constant.
            assert_eq!(n, unsafe { ffi::pd_struct_size(i as i32) }, "struct {i}");
        }
    }
}
