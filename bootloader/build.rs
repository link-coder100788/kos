fn main() {
    let out = std::env::var("OUT_DIR").unwrap();
    let base = if std::env::var_os("CARGO_FEATURE_PI5").is_some() { "0x80000" } else { "0x0" };
    let script = std::fs::read_to_string("boot.ld").unwrap().replace("BOOT_BASE", base);
    std::fs::write(format!("{out}/boot.ld"), script).unwrap();
    println!("cargo:rerun-if-changed=boot.ld");
    println!("cargo:rustc-link-arg-bins=-T{out}/boot.ld");
}
