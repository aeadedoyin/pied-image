//! cargo run --example resize -- in.jpg out.webp 1600

use pied::{Fit, Format, Options, Render};

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let [input, output, width] = args.as_slice() else {
        return Err("usage: resize <in> <out.jpg|webp|avif|png> <width>".into());
    };
    let format = match output.rsplit('.').next() {
        Some("webp") => Format::Webp,
        Some("avif") => Format::Avif,
        Some("png") => Format::Png,
        _ => Format::Jpeg,
    };
    let out = Render::new()
        .width(width.parse()?)
        .fit(Fit::Inside)
        .without_enlargement()
        .encode(&std::fs::read(input)?, format, &Options::new())?;
    std::fs::write(output, &out.data)?;
    println!("{}x{}, {} bytes", out.width, out.height, out.data.len());
    Ok(())
}
