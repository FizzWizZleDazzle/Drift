//! How the host words a problem for the terminal, the page and the overlay:
//! where it is, as path:line:column relative to the game folder, the line
//! of source with a caret under the place, and the other places the
//! problem names, such as the call whose arguments a body was compiled for.

use candela::Diagnostic;
use std::ops::Range;

/// A place in a game file. Lines and columns count from 1; a column counts
/// characters.
pub(crate) struct Place {
    pub path: String,
    pub line: usize,
    pub column: usize,
    /// The line's text, and the characters of it the place covers.
    text: String,
    width: usize,
}

/// `file` as the game names it: relative to the folder the game runs in
/// (the one with drift.toml), which on the web is the root of the page's
/// file system.
pub(crate) fn shown_path(file: &str) -> String {
    let path = std::path::Path::new(file);
    if let Ok(cwd) = std::env::current_dir() {
        if let Ok(rel) = path.strip_prefix(&cwd) {
            if !rel.as_os_str().is_empty() {
                return rel.to_string_lossy().into_owned();
            }
        }
    }
    file.strip_prefix("./").unwrap_or(file).to_owned()
}

/// Where byte range `span` of `file` is, read from the file.
pub(crate) fn place(file: &str, span: &Range<usize>) -> Option<Place> {
    if file.is_empty() {
        return None;
    }
    let text = std::fs::read_to_string(file).ok()?;
    if span.start > text.len() || !text.is_char_boundary(span.start) {
        return None;
    }
    let start = text[..span.start].rfind('\n').map_or(0, |i| i + 1);
    let end = text[span.start..].find('\n').map_or(text.len(), |i| span.start + i);
    let line = text[..span.start].matches('\n').count() + 1;
    let column = text[start..span.start].chars().count() + 1;
    let covered = span.end.clamp(span.start, end);
    let width = text.get(span.start..covered).map_or(1, |s| s.chars().count()).max(1);
    Some(Place { path: shown_path(file), line, column, text: text[start..end].trim_end_matches('\r').to_owned(), width })
}

impl Place {
    /// `path:line:column`.
    pub fn at(&self) -> String {
        format!("{}:{}:{}", self.path, self.line, self.column)
    }

    /// The line of source and a caret line under the place, each ending in
    /// a newline. Tabs before the place are kept, so the caret lines up.
    fn excerpt(&self) -> String {
        let number = self.line.to_string();
        let pad = " ".repeat(number.len());
        let lead: String = self.text.chars().take(self.column - 1).map(|c| if c == '\t' { '\t' } else { ' ' }).collect();
        format!("  {number} | {}\n  {pad} | {lead}{}\n", self.text, "^".repeat(self.width))
    }
}

/// The first line of `message`, the one a single-line view shows.
pub(crate) fn first_line(message: &str) -> &str {
    message.lines().next().unwrap_or("")
}

/// A diagnostic for the terminal and the page: `path:line:column: message
/// [code]`, the line of source with a caret, and a line for each related
/// place. `lead`, when not empty, goes before the message, such as the name
/// of the system that raised it.
pub(crate) fn describe(d: &Diagnostic, lead: &str) -> String {
    let message = if lead.is_empty() { d.message.clone() } else { format!("{lead}{}", d.message) };
    let mut out = match place(&d.filename, &d.span) {
        Some(p) => format!("{}: {message} [{}]\n{}", p.at(), d.code, p.excerpt()),
        None if d.filename.is_empty() => format!("{message} [{}]\n", d.code),
        None => format!("{}: {message} [{}]\n", shown_path(&d.filename), d.code),
    };
    for r in &d.related {
        match place(&r.filename, &r.span) {
            Some(p) => out.push_str(&format!("{}: note: {}\n{}", p.at(), r.message, p.excerpt())),
            None => out.push_str(&format!("{}: note: {}\n", shown_path(&r.filename), r.message)),
        }
    }
    out.trim_end().to_owned()
}

/// Whether `file` is one of the game's own files rather than the drift
/// module's or the standard library's: a path inside the game's folder.
pub(crate) fn in_game(file: &str) -> bool {
    let shown = shown_path(file);
    !shown.is_empty() && !std::path::Path::new(&shown).is_absolute() && !shown.starts_with("drift-module") && !shown.starts_with("..")
}

/// A run-time error as the game's author reads it: placed at the line of
/// the game's own code it came from. An error raised inside the drift
/// module or the standard library is placed at the innermost call in a
/// game file, with where it was raised as a note; the calls it came
/// through are kept as notes while they are the game's code.
pub(crate) fn from_game_code(d: &Diagnostic) -> Diagnostic {
    let calls = |r: &&candela::Related| r.message == "called from here" && in_game(&r.filename);
    let mut out = d.clone();
    if !in_game(&d.filename) {
        if let Some(call) = d.related.iter().find(calls) {
            out.filename = call.filename.clone();
            out.span = call.span.clone();
            out.related = vec![candela::Related {
                filename: d.filename.clone(),
                span: d.span.clone(),
                message: String::from("raised here, inside a function this line calls"),
            }];
            out.related.extend(d.related.iter().filter(calls).filter(|r| *r != call).take(2).cloned());
            return out;
        }
    }
    out.related.retain(|r| r.message != "called from here" || in_game(&r.filename));
    let mut kept = 0;
    out.related.retain(|r| {
        if r.message != "called from here" {
            return true;
        }
        kept += 1;
        kept <= 2
    });
    out
}

/// Where a diagnostic is, as `path:line:column`, or the path alone, or
/// nothing when it names no file.
pub(crate) fn where_of(d: &Diagnostic) -> String {
    match place(&d.filename, &d.span) {
        Some(p) => p.at(),
        None => shown_path(&d.filename),
    }
}

/// Where a related place is, as `path:line:column`.
pub(crate) fn where_of_related(r: &candela::Related) -> String {
    match place(&r.filename, &r.span) {
        Some(p) => p.at(),
        None => shown_path(&r.filename),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_diagnostic_shows_its_line_and_a_caret() {
        let dir = std::env::temp_dir().join(format!("drift_report_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let file = dir.join("torches.cdl");
        std::fs::write(&file, "fn glow(r: float) -> float {\n\treturn r * glow_scale;\n}\n").unwrap();
        let text = std::fs::read_to_string(&file).unwrap();
        let start = text.find("glow_scale").unwrap();
        let d = Diagnostic {
            filename: file.to_string_lossy().into_owned(),
            span: start..start + "glow_scale".len(),
            message: "Cannot find variable glow_scale in this scope".into(),
            code: "unknown_variable".into(),
            related: Vec::new(),
        };
        let shown = describe(&d, "");
        let lines: Vec<&str> = shown.lines().collect();
        assert!(lines[0].ends_with("torches.cdl:2:13: Cannot find variable glow_scale in this scope [unknown_variable]"), "{shown}");
        assert_eq!(lines[1], "  2 | \treturn r * glow_scale;");
        assert_eq!(lines[2], "    | \t           ^^^^^^^^^^");
        let _ = std::fs::remove_dir_all(&dir);
    }
}
