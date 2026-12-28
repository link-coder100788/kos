//! A KOS disk image (FAT, as kos-mkdisk makes it), opened for installing
//! packages into. Paths are absolute, as on KOS.

use std::fs::{self, OpenOptions};
use std::io::{Read, Write};

use fatfs::{DefaultTimeProvider, FileSystem, FsOptions, LossyOemCpConverter, StdIoWrapper};

type Fs = FileSystem<StdIoWrapper<fs::File>, DefaultTimeProvider, LossyOemCpConverter>;

pub struct Image {
    fs: Fs,
}

fn err<E: std::fmt::Debug>(what: &str, path: &str) -> impl FnOnce(fatfs::Error<E>) -> String {
    let what = what.to_string();
    let path = path.to_string();
    move |e| format!("{what} {path}: {e:?}")
}

fn rel(path: &str) -> &str {
    path.trim_start_matches('/')
}

impl Image {
    pub fn open(path: &str) -> Result<Image, String> {
        let file = OpenOptions::new().read(true).write(true).open(path).map_err(|e| format!("{path}: {e}"))?;
        let fs = FileSystem::new(StdIoWrapper::new(file), FsOptions::new()).map_err(|e| format!("{path}: not a FAT image: {e:?}"))?;
        Ok(Image { fs })
    }

    pub fn close(self) -> Result<(), String> {
        self.fs.unmount().map_err(|e| format!("unmounting: {e:?}"))
    }

    pub fn read(&self, path: &str) -> Option<Vec<u8>> {
        let mut f = self.fs.root_dir().open_file(rel(path)).ok()?;
        let mut data = Vec::new();
        f.read_to_end(&mut data).ok()?;
        Some(data)
    }

    pub fn exists(&self, path: &str) -> bool {
        self.fs.root_dir().open_file(rel(path)).is_ok()
    }

    pub fn mkdirs(&self, path: &str) -> Result<(), String> {
        let mut dir = self.fs.root_dir();
        for part in rel(path).split('/').filter(|p| !p.is_empty()) {
            dir = dir.create_dir(part).map_err(err("making", path))?;
        }
        Ok(())
    }

    pub fn write(&self, path: &str, data: &[u8]) -> Result<(), String> {
        if let Some((parent, _)) = rel(path).rsplit_once('/') {
            self.mkdirs(parent)?;
        }
        let mut f = self.fs.root_dir().create_file(rel(path)).map_err(err("writing", path))?;
        f.truncate().map_err(err("writing", path))?;
        f.write_all(data).map_err(|e| format!("writing {path}: {e}"))?;
        Ok(())
    }

    /// Removes a file, or a folder if it's empty. False if it wasn't there
    /// (or the folder isn't empty).
    pub fn remove(&self, path: &str) -> bool {
        self.fs.root_dir().remove(rel(path)).is_ok()
    }

    /// The names in a folder (none if it isn't one).
    pub fn list(&self, path: &str) -> Vec<String> {
        let Ok(dir) = (if rel(path).is_empty() { Ok(self.fs.root_dir()) } else { self.fs.root_dir().open_dir(rel(path)) }) else {
            return Vec::new();
        };
        dir.iter()
            .filter_map(|e| e.ok())
            .map(|e| e.file_name())
            .filter(|n| n != "." && n != "..")
            .collect()
    }
}
