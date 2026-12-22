/// What `uname` reports, in the order its fields are laid out.
pub const SYSTEM_UNAME: [&str; 5] = [
    "KOS",              // sysname
    "kos",              // nodename (the system.hostname setting wins)
    "0.1.0",            // release
    "KOS Kernel 0.1.0", // version
    "aarch64",          // machine
];

macro_rules! env_const {
    ($name:ident) => {
        pub const $name: &str = env!(stringify!($name));
    };
}

env_const!(GIT_HASH);
env_const!(BUILD_DATE);
env_const!(GIT_BRANCH);
env_const!(BUILD_VERSION);
env_const!(BUILD_PROFILE);
env_const!(BUILD_TARGET);
env_const!(RUSTC_VERSION);
env_const!(SOURCE_LINES);

pub trait Toggle {
    fn toggle(&mut self);
}

impl Toggle for bool {
    fn toggle(&mut self) {
        *self = !*self;
    }
}

pub fn is_prime(n: u64) -> bool {
    if n <= 1 { return false; }
    let mut i = 3;
    let limit = libm::sqrt(n as f64) as u64;
    if n % 2 == 0 { return n == 2; }
    while i <= limit {
        if n % i == 0 { return false; }
        i += 2;
    }
    true
}
