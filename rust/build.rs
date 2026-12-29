//! Builds the C library with the system compiler, so no `cc` crate is needed.

use std::path::{Path, PathBuf};
use std::process::Command;
use std::{env, fs, thread};

fn var(name: &str, target: &str) -> Option<String> {
    let scoped = format!("{name}_{}", target.replace('-', "_"));
    for key in [scoped.as_str(), name] {
        println!("cargo::rerun-if-env-changed={key}");
        if let Some(v) = env::var(key).ok().filter(|v| !v.is_empty()) {
            return Some(v);
        }
    }
    None
}

fn run(cmd: &mut Command) {
    let status = cmd
        .status()
        .unwrap_or_else(|e| panic!("pied-image: cannot run {cmd:?}: {e}"));
    assert!(status.success(), "pied-image: {cmd:?} failed");
}

fn main() {
    let root = PathBuf::from(env::var_os("CARGO_MANIFEST_DIR").unwrap());
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let target = env::var("TARGET").unwrap();
    let host = env::var("HOST").unwrap();
    let src = root.join("src");
    println!("cargo::rerun-if-changed={}", src.display());

    let cc = var("CC", &target).unwrap_or_else(|| {
        if target == host || target.contains("apple") {
            "cc".into()
        } else {
            format!("{}-gcc", target.replace("-unknown", ""))
        }
    });
    let mut cc = cc.split_whitespace().map(String::from).collect::<Vec<_>>();
    if target.contains("apple-darwin") {
        let arch = if target.starts_with("aarch64") { "arm64" } else { "x86_64" };
        cc.extend(["-arch".into(), arch.into()]);
    }
    if let Some(flags) = var("CFLAGS", &target) {
        cc.extend(flags.split_whitespace().map(String::from));
    }

    let skip = ["cli.c", "napi.c"];
    let mut files: Vec<PathBuf> = fs::read_dir(&src)
        .unwrap()
        .map(|e| e.unwrap().path())
        .filter(|p| p.extension().is_some_and(|x| x == "c"))
        .filter(|p| !skip.iter().any(|s| p.ends_with(s)))
        .collect();
    files.sort();

    let object = |c: &Path| out.join(c.file_name().unwrap()).with_extension("o");
    let jobs = env::var("NUM_JOBS").ok().and_then(|n| n.parse().ok());
    let chunk = files.len().div_ceil(jobs.unwrap_or(1).max(1));
    thread::scope(|s| {
        for group in files.chunks(chunk) {
            let (cc, src, object) = (&cc, &src, &object);
            s.spawn(move || {
                for c in group {
                    // Debug builds too: unoptimized codecs are unusably slow.
                    run(Command::new(&cc[0])
                        .args(&cc[1..])
                        .args(["-O2", "-std=gnu11", "-fPIC", "-pthread"])
                        .args(["-ffp-contract=off", "-fvisibility=hidden", "-c"])
                        .arg("-I")
                        .arg(src)
                        .arg(c)
                        .arg("-o")
                        .arg(object(c)));
                }
            });
        }
    });

    let lib = out.join("libpied.a");
    let _ = fs::remove_file(&lib);
    let ar = var("AR", &target).unwrap_or_else(|| "ar".into());
    run(Command::new(ar)
        .arg("rcs")
        .arg(&lib)
        .args(files.iter().map(|c| object(c))));

    println!("cargo::rustc-link-search=native={}", out.display());
    println!("cargo::rustc-link-lib=static=pied");
    if !target.contains("apple") {
        println!("cargo::rustc-link-lib=m");
        println!("cargo::rustc-link-lib=pthread");
    }
}
