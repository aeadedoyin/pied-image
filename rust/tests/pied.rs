use pied::{
    decode, detect, probe, Error, Fit, Format, Gravity, Image, Options, Overlay, Render, Text,
};

fn gradient(w: u32, h: u32) -> Image {
    let px: Vec<u8> = (0..h)
        .flat_map(|y| (0..w).flat_map(move |x| [(x * 255 / w) as u8, (y * 255 / h) as u8, 90]))
        .collect();
    Image::from_pixels(w, h, 3, &px).unwrap()
}

#[test]
fn encodes_every_delivery_format() {
    let src = gradient(200, 120);
    for f in [Format::Jpeg, Format::Webp, Format::Avif, Format::Png, Format::Gif, Format::Tiff] {
        let out = Render::new().width(100).encode(&src, f, &Options::new()).unwrap();
        assert_eq!((out.width, out.height), (100, 60));
        assert_eq!(detect(&out.data), Some(f));
        let info = probe(&out.data).unwrap();
        assert_eq!((info.width, info.height, info.format), (100, 60, f));
        let back = decode(&out.data).unwrap();
        assert_eq!((back.width(), back.height()), (100, 60));
    }
}

#[test]
fn fits_like_sharp() {
    let src = gradient(300, 200);
    let size = |r: Render| {
        let i = r.run(&src).unwrap();
        (i.width(), i.height())
    };
    assert_eq!(size(Render::new().size(100, 100)), (100, 100));
    assert_eq!(size(Render::new().size(100, 100).fit(Fit::Inside)), (100, 67));
    assert_eq!(size(Render::new().size(100, 100).fit(Fit::Outside)), (150, 100));
    assert_eq!(size(Render::new().size(100, 90).fit(Fit::Fill)), (100, 90));
    assert_eq!(size(Render::new().size(900, 900).fit(Fit::Inside).without_enlargement()), (300, 200));
    assert_eq!(size(Render::new().crop(10, 10, 50, 40).width(25)), (25, 20));
}

#[test]
fn draws_a_watermark() {
    let black = Image::from_pixels(400, 300, 3, &vec![0; 400 * 300 * 3]).unwrap();
    let mark = match Text::new("Ọlá Studio").draw() {
        Err(Error::Io) => return eprintln!("skipped: no system font"),
        mark => mark.unwrap(),
    };
    let ratio = f64::from(mark.height()) / f64::from(mark.width());
    let stamped = Render::new()
        .overlay(Overlay::new(&mark).opacity(0.5).stamp(
            &[(100.0, 75.0), (300.0, 225.0)],
            120.0,
            120.0 * ratio,
            -30.0,
        ))
        .run(&black)
        .unwrap();
    let lit = |x0: usize, y0: usize| {
        (0..150 * 200).any(|i| stamped.pixels()[((y0 + i / 200) * 400 + x0 + i % 200) * 3] > 60)
    };
    assert!(lit(0, 0) && lit(200, 150));
    assert!(!lit(200, 0) && !lit(0, 150));
    assert!(stamped.pixels().iter().all(|v| *v <= 129));
}

#[test]
fn draws_svg_overlays() {
    let svg = r##"<svg xmlns="http://www.w3.org/2000/svg" width="20" height="10"><rect width="20" height="10" fill="#f00"/></svg>"##;
    let out = Render::new()
        .overlay(Overlay::new(svg).gravity(Gravity::SouthEast))
        .run(&gradient(100, 100))
        .unwrap();
    assert_eq!(&out.pixels()[(95 * 100 + 90) * 3..][..3], [255, 0, 0]);
    assert_eq!(out.pixels()[(85 * 100 + 90) * 3 + 2], 90);
}

#[test]
fn reports_bad_input() {
    assert_eq!(decode(b"definitely not an image").unwrap_err(), Error::Unsupported);
    assert_eq!(probe(&[]).unwrap_err(), Error::Unsupported);
    let jpeg = gradient(256, 256).encode(Format::Jpeg, &Options::new()).unwrap();
    let cut = &jpeg[..jpeg.len() / 2];
    assert_eq!(Render::new().run(cut).unwrap_err(), Error::Corrupt);
    assert!(Render::new().allow_truncated().run(cut).is_ok());
    assert_eq!(Render::new().max_pixels(1000).run(&*jpeg).unwrap_err(), Error::TooLarge);
    assert_eq!(Image::from_pixels(2, 2, 3, &[0; 11]).unwrap_err(), Error::InvalidArgument);
}

#[test]
fn renders_from_many_threads() {
    let jpeg = gradient(640, 480).encode(Format::Jpeg, &Options::new()).unwrap();
    let r = Render::new().width(200);
    let want = r.encode(&*jpeg, Format::Webp, &Options::new()).unwrap();
    std::thread::scope(|s| {
        for _ in 0..8 {
            s.spawn(|| {
                let got = r.encode(&*jpeg, Format::Webp, &Options::new()).unwrap();
                assert_eq!(&*got.data, &*want.data);
            });
        }
    });
}
