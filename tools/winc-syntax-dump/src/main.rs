// Dumps Winc's tokens and line states for files, for ycode's differential test.
use winc_syntax::{LineState, Token, highlight_line, detect_with_first_line};

fn state(s: LineState) -> (u8, u8, u16) {
    match s {
        LineState::Normal => (0, 0, 0),
        LineState::BlockComment { index, depth } => (1, index, depth as u16),
        LineState::TripleDouble => (2, 0, 0),
        LineState::TripleSingle => (3, 0, 0),
        LineState::Backtick => (4, 0, 0),
        LineState::DoubleQuote => (5, 0, 0),
        LineState::SingleQuote => (6, 0, 0),
        LineState::Raw0 => (7, 0, 0),
        LineState::Raw1 => (8, 0, 0),
        LineState::Raw2 => (9, 0, 0),
        LineState::Fence { tilde, language, inner } => (10, tilde as u8, (language as u16) << 8 | inner as u16),
        LineState::CppRaw(h) => (11, 0, h),
        LineState::Heredoc(h) => (12, 0, h),
        LineState::LongString(l) => (13, l, 0),
        LineState::LongComment(l) => (14, l, 0),
        LineState::BlockString(i) => (15, i, 0),
        LineState::Percent { open, depth } => (16, open, depth as u16),
        LineState::Tag(k) => (17, k, 0),
        LineState::Embedded { script, inner } => (18, script as u8, inner as u16),
        LineState::StyleValue => (19, 0, 0),
        LineState::BlockScalar(k) => (20, k, 0),
    }
}

fn main() {
    let mut out = String::new();
    for path in std::env::args().skip(1) {
        let Ok(bytes) = std::fs::read(&path) else { continue }; let text = String::from_utf8_lossy(&bytes).into_owned();
        let name = std::path::Path::new(&path).file_name().unwrap().to_string_lossy().to_string();
        let first = text.lines().next().unwrap_or("");
        let lang = detect_with_first_line(&name, first);
        out += &format!("F {} {}\n", name, lang.id);
        let mut st = LineState::Normal;
        let mut tokens: Vec<Token> = Vec::new();
        for line in text.split('\n').take(400) {
            let line = line.strip_suffix('\r').unwrap_or(line);
            let chars: Vec<char> = line.chars().collect();
            if chars.len() > 10000 { break; }
            let (t, a, b) = state(st);
            let next = highlight_line(lang, &chars, st, &mut tokens);
            out += &format!("L {} {} {} {}", t, a, b, tokens.len());
            for k in &tokens { out += &format!(" {},{},{}", k.start, k.end, k.kind as u8); }
            out.push('\n');
            st = next;
        }
        let (t, a, b) = state(st);
        out += &format!("E {} {} {}\n", t, a, b);
    }
    print!("{out}");
}
