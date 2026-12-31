//! Sway's IPC: "i3-ipc", the length and the kind of the message, then JSON.

use serde_json::Value;
use std::io::{self, Read, Write};
use std::os::unix::net::UnixStream;
use std::time::Duration;

const RUN_COMMAND: u32 = 0;
const SUBSCRIBE: u32 = 2;
const GET_OUTPUTS: u32 = 3;
const GET_INPUTS: u32 = 100;
const MOST_BYTES: usize = 16 << 20;

pub struct Sway(UnixStream);

fn bad(why: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, why)
}

impl Sway {
    pub fn connect() -> io::Result<Sway> {
        let path = std::env::var_os("SWAYSOCK")
            .ok_or_else(|| io::Error::new(io::ErrorKind::NotFound, "SWAYSOCK is not set"))?;
        let stream = UnixStream::connect(path)?;
        stream.set_read_timeout(Some(Duration::from_secs(10)))?;
        Ok(Sway(stream))
    }

    fn send(&mut self, kind: u32, payload: &str) -> io::Result<()> {
        let mut message = b"i3-ipc".to_vec();
        message.extend((payload.len() as u32).to_ne_bytes());
        message.extend(kind.to_ne_bytes());
        message.extend(payload.as_bytes());
        self.0.write_all(&message)
    }

    pub fn receive(&mut self) -> io::Result<Value> {
        let mut head = [0; 14];
        self.0.read_exact(&mut head)?;
        let length = u32::from_ne_bytes([head[6], head[7], head[8], head[9]]) as usize;
        if &head[..6] != b"i3-ipc" || length > MOST_BYTES {
            return Err(bad("not an answer from sway"));
        }
        let mut body = vec![0; length];
        self.0.read_exact(&mut body)?;
        // window titles and monitor names can hold broken UTF-8
        serde_json::from_str(&String::from_utf8_lossy(&body)).map_err(|_| bad("sway sent broken JSON"))
    }

    fn ask(&mut self, kind: u32, payload: &str) -> io::Result<Value> {
        self.send(kind, payload)?;
        self.receive()
    }

    pub fn outputs(&mut self) -> io::Result<Vec<Value>> {
        Ok(self.ask(GET_OUTPUTS, "")?.as_array().cloned().unwrap_or_default())
    }

    pub fn inputs(&mut self) -> io::Result<Vec<Value>> {
        Ok(self.ask(GET_INPUTS, "")?.as_array().cloned().unwrap_or_default())
    }

    pub fn run(&mut self, command: &str) -> io::Result<()> {
        let results = self.ask(RUN_COMMAND, command)?;
        match results.as_array().into_iter().flatten().find(|r| r["success"] != true) {
            Some(failed) => Err(bad(failed["error"].as_str().unwrap_or("sway refused the command"))),
            None => Ok(()),
        }
    }

    /// After this, `receive` waits for the events, however long they take.
    pub fn subscribe(&mut self, event: &str) -> io::Result<()> {
        if self.ask(SUBSCRIBE, &format!("[\"{event}\"]"))?["success"] != true {
            return Err(bad("sway refused the subscription"));
        }
        self.0.set_read_timeout(None)
    }
}
