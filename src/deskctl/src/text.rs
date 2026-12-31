//! Titles and artists tidied up, for English and Arabic. Checked against tests/ fixtures;
//! tests/fixtures.rs holds its answers.

use regex::Regex;
use std::sync::LazyLock;

const TITLE_MAX: usize = 28;
const ARTIST_MAX: usize = 18;
const SEP: &str = " · ";

fn regex(pattern: &str) -> Regex {
    Regex::new(pattern).expect("built-in pattern")
}

// Python's idea of a letter (\w): Rust's also takes in Arabic vowel marks
static WORD: LazyLock<Regex> = LazyLock::new(|| regex(r"[\p{L}\p{N}_]"));
static BRACKETS: LazyLock<Regex> = LazyLock::new(|| regex(r"\s*[(\[【]([^)\]】]*)[)\]】]"));
// Words that make a bracketed tag junk, like "(Official Music Video)" or "(فيديو كليب)"
static JUNK_WORD: LazyLock<Regex> = LazyLock::new(|| {
    regex(concat!(
        r"(?i)^(?:official|video|audio|lyrics?|visuali[sz]er|music|hd|hq|4k|1080p|remaster(?:ed)?|",
        r"m/?v|clip|explicit|فيديو|كليب|كلمات|حصريا|حصريًا|اوديو|أوديو|بالكلمات)"
    ))
});
static JUNK_TAIL: LazyLock<Regex> = LazyLock::new(|| regex(r"(?i)\s*(?:[-|–—]\s*YouTube(?: Music)?|\|.*)$"));
static DASH: LazyLock<Regex> = LazyLock::new(|| regex(r"\s+[-–—]\s+"));
// Bare quality tags at the end: "Song 4K", "Song HD"
static QUALITY_TAIL: LazyLock<Regex> = LazyLock::new(|| regex(r"(?i)(?:\s+(?:4k|hd|hq|1080p|720p))+$"));
static SPACES: LazyLock<Regex> = LazyLock::new(|| regex(r"\s{2,}"));
static TOPIC: LazyLock<Regex> = LazyLock::new(|| regex(r"(?i)\s*-\s*Topic$|VEVO$"));

fn is_word(c: Option<char>) -> bool {
    c.is_some_and(|c| WORD.is_match(c.encode_utf8(&mut [0; 4])))
}

/// Does a junk word stand on its own somewhere in this?
fn has_junk(inside: &str) -> bool {
    inside.char_indices().any(|(at, _)| {
        !is_word(inside[..at].chars().next_back())
            && JUNK_WORD.find(&inside[at..]).is_some_and(|m| !is_word(inside[at + m.end()..].chars().next()))
    })
}

pub fn clean_title(title: &str) -> String {
    let title = BRACKETS.replace_all(
        title,
        |c: &regex::Captures| {
            if has_junk(&c[1]) {
                String::new()
            } else {
                c[0].to_string()
            }
        },
    );
    let title = JUNK_TAIL.replace_all(&title, "");
    let title = QUALITY_TAIL.replace_all(title.trim(), "");
    SPACES.replace_all(&title, " ").trim_matches(|c| " -|·–—".contains(c)).to_string()
}

pub fn clean_artist(artist: &str) -> String {
    TOPIC.replace_all(artist, "").trim().to_string()
}

fn squash(text: &str) -> String {
    let letters: String = text.chars().filter(|&c| is_word(Some(c))).collect();
    // the two case folds that lowercasing misses and that turn up in names
    letters.to_lowercase().replace('ß', "ss").replace('ς', "σ")
}

/// YouTube titles are often "Artist - Song" with the channel as artist. Returns (title, artist).
pub fn split_artist(title: &str, artist: &str, url: &str) -> (String, String) {
    if let Some(dash) = DASH.find(title) {
        let (left, right) = (&title[..dash.start()], &title[dash.end()..]);
        if !left.is_empty() && !right.is_empty() {
            let (a, l) = (squash(artist), squash(left));
            if artist.is_empty() || url.contains("youtu") || l.contains(&a) || a.contains(&l) {
                return (right.to_string(), left.to_string());
            }
        }
    }
    let artist = if !artist.is_empty() && squash(title).contains(&squash(artist)) { "" } else { artist };
    (title.to_string(), artist.to_string())
}

/// The title and artist to show, from what the player sent.
pub fn tidy(title: &str, artist: &str, url: &str) -> (String, String) {
    let clean = clean_title(title);
    let clean = if clean.is_empty() { title } else { &clean };
    split_artist(clean, &clean_artist(artist), url)
}

pub fn clip(text: &str, limit: usize) -> String {
    if text.chars().count() <= limit {
        return text.to_string();
    }
    let cut: String = text.chars().take(limit - 1).collect();
    format!("{}…", cut.trim_end())
}

fn escape(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    for c in text.chars() {
        match c {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '"' => out.push_str("&quot;"),
            '\'' => out.push_str("&#x27;"),
            c => out.push(c),
        }
    }
    out
}

fn icon_for(player: &str, url: &str) -> &'static str {
    let key = format!("{player} {url}").to_lowercase();
    [
        ("youtube", "\u{f05c3}"),
        ("youtu.be", "\u{f05c3}"),
        ("twitch", "\u{f0543}"),
        ("spotify", "\u{f04c7}"),
        ("mpv", "\u{f36e}"),
        ("vlc", "\u{f057c}"),
    ]
    .iter()
    .find(|(needle, _)| key.contains(needle))
    .map_or("\u{f075a}", |&(_, icon)| icon) // music note (Anghami and everything else)
}

fn json(text: &str) -> String {
    serde_json::Value::from(text).to_string()
}

/// The line waybar reads. `dim` is the colour of the artist.
pub fn render(player: &str, status: &str, artist: &str, raw_title: &str, url: &str, dim: &str) -> String {
    if !matches!(status, "Playing" | "Paused") || raw_title.is_empty() {
        return r#"{"text": ""}"#.to_string();
    }
    let (title, by) = tidy(raw_title, artist, url);
    let mut text = escape(&clip(&title, TITLE_MAX));
    if !by.is_empty() {
        text += &format!(r#"<span color="{dim}">{SEP}{}</span>"#, escape(&clip(&by, ARTIST_MAX)));
    }
    let tooltip = if artist.is_empty() { raw_title.to_string() } else { format!("{raw_title}\n{artist}") };
    format!(
        r#"{{"text": {}, "tooltip": {}, "class": {}}}"#,
        json(&format!("{}  {text}", icon_for(player, url))),
        json(&escape(&tooltip)),
        json(&status.to_lowercase())
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn same_lines_as_media_py() {
        let fixture: serde_json::Value = serde_json::from_str(include_str!("../tests/fixtures/songs.json")).unwrap();
        let songs = fixture["songs"].as_array().unwrap();
        assert!(songs.len() >= 40);
        for song in songs {
            let get = |key: &str| song[key].as_str().unwrap();
            let line = render(
                get("player"),
                get("status"),
                get("artist"),
                get("title"),
                get("url"),
                fixture["dim"].as_str().unwrap(),
            );
            assert_eq!(line, get("line"), "{:?} by {:?}", get("title"), get("artist"));
        }
    }
}
