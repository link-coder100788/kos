//! Argon2id password hashing, for user accounts. Hashes are PHC strings
//! (`$argon2id$v=19$m=19456,t=2,p=1$salt$hash`), so they carry their own
//! salt and parameters, and the parameters can change later without
//! breaking old hashes.

use alloc::string::{String, ToString};
use argon2::{Argon2, PasswordHasher, PasswordVerifier};

/// The hasher for new passwords: OWASP's parameters, or, in the browser
/// demo (feature `web`), cheap ones (256 KiB, 1 pass), since there the
/// usual cost takes minutes and the disk doesn't outlive the page.
/// Verifying always uses the parameters stored in the hash.
fn hasher() -> Argon2<'static> {
    #[cfg(feature = "web")]
    {
        let params = argon2::Params::new(256, 1, 1, None).expect("valid Argon2 parameters");
        Argon2::new(argon2::Algorithm::Argon2id, argon2::Version::V0x13, params)
    }
    #[cfg(not(feature = "web"))]
    Argon2::default()
}

const SALT_LEN: usize = 16;

/// Hashes `password` with a fresh random salt, using OWASP's Argon2id
/// parameters (19 MiB, 2 passes, 1 lane). The memory comes from the
/// kernel heap, and a hash takes a while: keep it off the UI task.
pub fn hash(password: &[u8]) -> Result<String, &'static str> {
    if !crate::rand::available() {
        return Err("no random number generator to salt the password with");
    }
    let mut salt = [0u8; SALT_LEN];
    crate::rand::fill(&mut salt);
    Ok(hasher()
        .hash_password_with_salt(password, &salt)
        .expect("the default parameters and a 16-byte salt are valid")
        .to_string())
}

/// Checks `password` against a PHC string from `hash`, with the parameters
/// stored in it. A malformed string never matches.
pub fn verify(password: &[u8], phc: &str) -> bool {
    Argon2::default().verify_password(password, phc).is_ok()
}

#[cfg(feature = "test")]
pub mod tests {
    use crate::println;
    use super::*;

    fn test_hash_pipeline() {
        let password = b"password67";
        let hash = hash(password).unwrap();
        println!("{:?}'s hash is {}", password, hash);
        let result = verify(password, &hash);
        assert!(result);
    }

    pub fn run() {
        crate::test::run_all(&[
            &test_hash_pipeline,
        ]);
    }
}
