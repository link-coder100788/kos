use std::process::Command;

fn main() {
    let hash = Command::new("git")
        .args(["rev-parse", "--short", "HEAD"])
        .output()
        .expect("Failed to get git hash");
    let hash = String::from_utf8(hash.stdout).unwrap();
    println!("cargo:rustc-env=GIT_HASH={}", hash);

    let date = Command::new("date")
        .args(["+%Y-%m-%d %H:%M:%S UTC"])
        .output()
        .expect("failed to get build date");
    let date = String::from_utf8(date.stdout).unwrap();
    println!("cargo:rustc-env=BUILD_DATE={}", date);

    let branch = Command::new("git")
        .args(["rev-parse", "--abbrev-ref", "HEAD"])
        .output()
        .expect("failed to get branch");
    let branch = String::from_utf8(branch.stdout).unwrap();
    println!("cargo:rustc-env=GIT_BRANCH={}", branch);

    println!("cargo:rustc-env=BUILD_VERSION={}", std::env::var("CARGO_PKG_VERSION").unwrap());
    println!("cargo:rustc-env=BUILD_PROFILE={}", std::env::var("PROFILE").unwrap());
    println!("cargo:rustc-env=BUILD_TARGET={}", std::env::var("TARGET").unwrap());

    let rustc = Command::new("rustc")
        .arg("--version")
        .output()
        .expect("failed to get rustc version");
    let rustc = String::from_utf8(rustc.stdout).unwrap();
    println!("cargo:rustc-env=RUSTC_VERSION={}", rustc);

    let dir = std::env::var("CARGO_MANIFEST_DIR").unwrap();
    println!("cargo:rerun-if-changed=linker.ld");
    println!("cargo:rustc-link-arg-bins=-T{dir}/linker.ld");
}
