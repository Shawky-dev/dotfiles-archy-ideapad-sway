use std::fs;
use std::io::{self, Write};
use std::os::unix::ffi::OsStringExt;
use std::path::{Path, PathBuf};

pub fn env_dir(name: &str) -> Option<PathBuf> {
    std::env::var_os(name).filter(|v| !v.is_empty()).map(PathBuf::from)
}

pub fn home() -> PathBuf {
    env_dir("HOME").unwrap_or_else(|| "/".into())
}

pub fn state_home() -> PathBuf {
    env_dir("XDG_STATE_HOME").unwrap_or_else(|| home().join(".local/state"))
}

pub fn runtime_dir() -> Option<PathBuf> {
    env_dir("XDG_RUNTIME_DIR")
}

pub fn read(path: &Path) -> String {
    fs::read_to_string(path).map(|s| s.trim().to_string()).unwrap_or_default()
}

/// A line on stdout. When nobody reads it any more, that is the end.
pub fn emit(line: impl Into<Vec<u8>>) {
    let mut bytes = line.into();
    bytes.push(b'\n');
    let mut out = io::stdout().lock();
    if out.write_all(&bytes).and_then(|()| out.flush()).is_err() {
        std::process::exit(0);
    }
}

pub fn emit_path(path: PathBuf) {
    emit(path.into_os_string().into_vec());
}

/// Like eprintln!, which panics when stderr is gone.
pub fn complain(why: &str) {
    let _ = writeln!(io::stderr(), "deskctl: {why}");
}

pub fn parent() -> libc::pid_t {
    // SAFETY: getppid cannot fail
    unsafe { libc::getppid() }
}

/// For the programs that keep running: end with the parent (waybar, gtklock) and as soon as
/// nobody reads stdout, also while there is nothing to say. `started_under` is the parent at
/// the very start, in case it died before we got here.
pub fn die_with_parent(started_under: libc::pid_t) {
    // SAFETY: plain system calls
    unsafe { libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGTERM) };
    if parent() != started_under {
        std::process::exit(0);
    }
    std::thread::spawn(|| loop {
        // No events asked for: only an error or a hang up wakes this
        let mut out = libc::pollfd { fd: 1, events: 0, revents: 0 };
        // SAFETY: one valid pollfd
        let n = unsafe { libc::poll(&mut out, 1, -1) };
        if n > 0 && out.revents & (libc::POLLERR | libc::POLLHUP | libc::POLLNVAL) != 0 {
            std::process::exit(0);
        }
        std::thread::sleep(std::time::Duration::from_millis(100));
    });
}

/// Exclusive lock on a file or folder, held until the returned file is dropped.
pub fn lock(path: &Path) -> Option<fs::File> {
    use std::os::fd::AsRawFd;
    let file = fs::File::open(path).or_else(|_| fs::OpenOptions::new().create(true).append(true).open(path)).ok()?;
    // SAFETY: the descriptor is open
    (unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX) } == 0).then_some(file)
}
