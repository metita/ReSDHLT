//! Runs the four compile stages in a worker thread and streams their output.

use std::cell::Cell;
use std::collections::{HashMap, HashSet};
use std::fs::{File, OpenOptions};
use std::io::{BufRead, BufReader, Read, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{channel, Receiver, Sender};
use std::sync::Arc;
use std::thread::{self, JoinHandle};
use std::time::Instant;

use fs2::FileExt;

use crate::i18n::tr;
use crate::options::Options;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Stage {
    Csg,
    Bsp,
    Vis,
    Rad,
}

impl Stage {
    pub fn exe(self) -> &'static str {
        match self {
            Stage::Csg => "sdHLCSG",
            Stage::Bsp => "sdHLBSP",
            Stage::Vis => "sdHLVIS",
            Stage::Rad => "sdHLRAD",
        }
    }

    pub fn name(self) -> &'static str {
        match self {
            Stage::Csg => "CSG",
            Stage::Bsp => "BSP",
            Stage::Vis => "VIS",
            Stage::Rad => "RAD",
        }
    }

    /// One line on what this stage is for, shown next to the progress row.
    pub fn purpose(self) -> &'static str {
        match self {
            Stage::Csg => tr("Recorta los brushes entre sí y resuelve las texturas"),
            Stage::Bsp => tr("Construye el árbol BSP, fusiona y subdivide las caras"),
            Stage::Vis => tr("Calcula qué se ve desde dónde (el PVS). Define los FPS"),
            Stage::Rad => tr("Calcula la iluminación. Es ~95% del tiempo total"),
        }
    }
}

pub const STAGES: [Stage; 4] = [Stage::Csg, Stage::Bsp, Stage::Vis, Stage::Rad];

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LineKind {
    Normal,
    Command,
    Warning,
    Error,
    Success,
}

#[derive(Debug)]
pub enum Msg {
    Line(LineKind, String),
    Lighting(Pause),
    StageStart(Stage),
    /// Stage finished: seconds taken, and whether it succeeded.
    StageDone(Stage, f64, bool),
    /// The whole run finished: total seconds and an explicit outcome.
    Finished(f64, RunOutcome),
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RunOutcome {
    Succeeded,
    Failed,
    Cancelled,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Pause {
    Unavailable,
    Running,
    Pausing,
    Paused,
    Resuming,
}

pub struct Job {
    pub rx: Receiver<Msg>,
    cancel: Arc<AtomicBool>,
    control: Sender<u8>,
    pub pause: Cell<Pause>,
    worker: Option<JoinHandle<()>>,
}

impl Job {
    pub fn cancelling(&self) -> bool {
        self.cancel.load(Ordering::SeqCst)
    }

    pub fn toggle_pause(&self) {
        let (byte, pending) = match self.pause.get() {
            Pause::Running => (b'P', Pause::Pausing),
            Pause::Paused => (b'R', Pause::Resuming),
            _ => return,
        };
        if !self.cancelling() && self.control.send(byte).is_ok() {
            self.pause.set(pending);
        }
    }

    pub fn cancel(&self) {
        self.pause.set(Pause::Unavailable);
        self.cancel.store(true, Ordering::SeqCst);
    }

    /// Used while the application is closing so the compiler cannot be left
    /// running after the GUI disappears.
    pub fn cancel_and_wait(&mut self) {
        self.cancel();
        if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
    }
}

impl Drop for Job {
    fn drop(&mut self) {
        self.cancel.store(true, Ordering::SeqCst);
    }
}

fn classify(line: &str) -> LineKind {
    let l = line.to_ascii_lowercase();
    if l.contains("error") || l.contains("fatal") || l.starts_with("leak") {
        LineKind::Error
    } else if l.contains("warning") || l.contains("leaked") {
        LineKind::Warning
    } else {
        LineKind::Normal
    }
}

/// Reads a stream and emits complete lines, treating both '\n' and '\r' as
/// terminators.
///
/// The compilers draw their progress meter by rewriting one line with carriage
/// returns. Reading with a normal line iterator would hold all of that in a
/// single enormous "line" until the stage ended, so the log would sit empty and
/// then dump everything at once.
fn pump<R: Read>(reader: R, tx: &Sender<Msg>, control: bool) {
    let mut reader = BufReader::new(reader);
    let mut buf = [0u8; 4096];
    let mut line: Vec<u8> = Vec::with_capacity(256);

    loop {
        let n = match reader.read(&mut buf) {
            Ok(0) => break,
            Ok(n) => n,
            Err(_) => break,
        };
        for &b in &buf[..n] {
            if b == b'\n' || b == b'\r' {
                if !line.is_empty() {
                    let text = String::from_utf8_lossy(&line).trim_end().to_string();
                    let state = if control {
                        match text.as_str() {
                            "[ReSDHLT] ready" | "[ReSDHLT] resumed" => Some(Pause::Running),
                            "[ReSDHLT] paused" => Some(Pause::Paused),
                            "[ReSDHLT] done" => Some(Pause::Unavailable),
                            _ => None,
                        }
                    } else {
                        None
                    };
                    if let Some(state) = state {
                        let _ = tx.send(Msg::Lighting(state));
                    } else if !text.is_empty() {
                        let _ = tx.send(Msg::Line(classify(&text), text));
                    }
                    line.clear();
                }
            } else {
                line.push(b);
            }
        }
    }

    if !line.is_empty() {
        let text = String::from_utf8_lossy(&line).trim_end().to_string();
        if !text.is_empty() {
            let _ = tx.send(Msg::Line(classify(&text), text));
        }
    }
}

fn tool_path(tools_dir: &str, exe: &str) -> Option<PathBuf> {
    let dir = Path::new(tools_dir.trim());
    for candidate in [format!("{exe}.exe"), exe.to_string()] {
        let p = dir.join(candidate);
        if p.is_file() {
            return Some(p);
        }
    }
    None
}

#[derive(Debug, Clone)]
struct PlannedCommand {
    stage: Stage,
    exe: PathBuf,
    args: Vec<String>,
    target: PathBuf,
    work_dir: Option<PathBuf>,
}

/// Immutable snapshot consumed by the worker. Preview and execution are both
/// generated by the same command builder, so edits made while a job is running
/// can never alter its targets or arguments.
#[derive(Debug, Clone)]
pub struct CompilePlan {
    opts: Options,
    /// Frozen for the job even when the workspace is relocated.
    mod_dir: Option<PathBuf>,
    local_models: bool,
    commands: Vec<PlannedCommand>,
}

fn stage_enabled(opts: &Options, stage: Stage) -> bool {
    match stage {
        Stage::Csg => opts.run_csg,
        Stage::Bsp => opts.run_bsp,
        Stage::Vis => opts.run_vis,
        Stage::Rad => opts.run_rad,
    }
}

/// Exit code of a failed stage, with a hint for the crashes worth naming. A
/// tool that crashes writes nothing to its log, so this is all there is.
fn exit_detail(code: Option<i32>) -> String {
    let Some(code) = code else {
        return String::new();
    };
    let hex = code as u32;
    let hint = match hex {
        0xC000_0005 => tr(": se cerró por un acceso inválido a memoria"),
        0xC000_00FD => tr(": se quedó sin pila"),
        0xC000_0409 => tr(": se cerró por un error interno"),
        _ => "",
    };
    if hex >= 0xC000_0000 {
        let code = format!("0x{hex:08X}");
        tf!(" (código {code}{hint})", code, hint)
    } else {
        tf!(" (código {code})", code)
    }
}

/// `base` plus `.ext`. `Path::with_extension` would eat a dot that belongs to
/// the map name: the base of `pl_2.1.map` is `pl_2.1`, and its bsp must be
/// `pl_2.1.bsp`, not `pl_2.bsp`.
fn sibling(base: &Path, ext: &str) -> PathBuf {
    let mut name = base.as_os_str().to_os_string();
    name.push(".");
    name.push(ext);
    PathBuf::from(name)
}

fn predicted_map(opts: &Options) -> PathBuf {
    let source = PathBuf::from(opts.map_path.trim());
    opts.work_dir()
        .and_then(|dir| source.file_name().map(|name| dir.join(name)))
        .unwrap_or(source)
}

/// Match real entity references before overriding RAD's Steam lookup. Search
/// beside the *source*, never beside the generated workspace copy. This
/// handles both <mod>/maps and project/{fuente,cstrike/models} layouts.
fn local_model_dir(source: &Path) -> Option<PathBuf> {
    let source = std::path::absolute(source).ok()?;
    let mut roots = Vec::new();
    for base in source.parent()?.ancestors().take(2) {
        for folder in [
            "",
            "cstrike",
            "cstrike_downloads",
            "cstrike_addon",
            "valve",
            "assets",
        ] {
            let dir = if folder.is_empty() {
                base.to_owned()
            } else {
                base.join(folder)
            };
            if dir.join("models").is_dir() {
                roots.push(dir);
            }
        }
    }
    if roots.is_empty() {
        return None;
    }

    let mut reader = BufReader::new(File::open(source).ok()?);
    let mut line = Vec::new();
    let mut models = HashSet::new();
    loop {
        line.clear();
        if reader.read_until(b'\n', &mut line).ok()? == 0 {
            break;
        }
        let text = String::from_utf8_lossy(&line);
        let mut parts = text.trim_start().split('"');
        if parts.next() != Some("")
            || !parts
                .next()
                .is_some_and(|key| key.eq_ignore_ascii_case("model"))
            || !parts.next().is_some_and(|gap| gap.trim().is_empty())
        {
            continue;
        }
        let Some(name) = parts.next() else { continue };
        let relative = PathBuf::from(name.replace('\\', "/"));
        if relative
            .extension()
            .is_some_and(|ext| ext.eq_ignore_ascii_case("mdl"))
            && relative
                .components()
                .all(|part| matches!(part, std::path::Component::Normal(_)))
        {
            models.insert(relative);
        }
    }
    // Prefer the nearest root on ties. A directory with unrelated models
    // must not displace the engine's own search paths.
    let mut best = None;
    let mut matched = 0;
    for dir in roots {
        let count = models
            .iter()
            .filter(|name| dir.join(name).is_file())
            .count();
        if count > matched {
            matched = count;
            best = Some(dir);
        }
        if count == models.len() {
            break;
        }
    }
    best
}

fn rad_model_dir(opts: &Options, game: Option<&Path>) -> (Option<PathBuf>, bool) {
    if !opts.run_rad
        || opts
            .rad_args()
            .iter()
            .any(|arg| arg.eq_ignore_ascii_case("-moddir"))
    {
        return (None, false);
    }
    // GamePrefs has already checked that the selected game folder exists.
    if let Some(dir) = game {
        return (Some(dir.to_owned()), false);
    }
    let local = local_model_dir(Path::new(opts.map_path.trim()));
    let detected = local.is_some();
    (local, detected)
}

fn commands_for(opts: &Options, map: &Path, mod_dir: Option<&Path>) -> Vec<PlannedCommand> {
    let base = map.with_extension("");
    let work_dir = map.parent().map(Path::to_path_buf);
    STAGES
        .iter()
        .copied()
        .filter(|stage| stage_enabled(opts, *stage))
        .map(|stage| {
            let exe = tool_path(&opts.tools_dir, stage.exe())
                .unwrap_or_else(|| Path::new(opts.tools_dir.trim()).join(stage.exe()));
            let args = match stage {
                Stage::Csg => opts.csg_args(),
                Stage::Bsp => opts.bsp_args(),
                Stage::Vis => opts.vis_args(),
                Stage::Rad => {
                    let mut args = opts.rad_args();
                    if let Some(dir) = mod_dir {
                        args.splice(0..0, ["-moddir".to_string(), dir.display().to_string()]);
                    }
                    args
                }
            };
            PlannedCommand {
                stage,
                exe,
                args,
                // The tools strip whatever follows the last dot, so a bare
                // `pl_2.1` would turn into `pl_2`. Passing `pl_2.1.bsp` gives
                // them an extension to strip.
                target: if stage == Stage::Csg {
                    map.to_path_buf()
                } else {
                    sibling(&base, "bsp")
                },
                work_dir: work_dir.clone(),
            }
        })
        .collect()
}

/// Blocking problems checked both by the button state and immediately before
/// starting. The second check closes the race where a file disappears between
/// UI refreshes.
pub fn validation_errors(opts: &Options) -> Vec<String> {
    let mut errors = opts.extra_args_errors();
    if !STAGES.iter().any(|stage| stage_enabled(opts, *stage)) {
        errors.push(tr("Activa al menos una etapa (CSG, BSP, VIS o RAD).").to_string());
    }

    let map = Path::new(opts.map_path.trim());
    if opts.map_path.trim().is_empty() || !map.is_file() {
        errors.push(tr("Selecciona un archivo .map válido.").to_string());
    } else if !map
        .extension()
        .and_then(|ext| ext.to_str())
        .map(|ext| ext.eq_ignore_ascii_case("map"))
        .unwrap_or(false)
    {
        errors.push(tr("El archivo fuente debe tener extensión .map.").to_string());
    }

    for stage in STAGES.iter().copied().filter(|s| stage_enabled(opts, *s)) {
        if tool_path(&opts.tools_dir, stage.exe()).is_none() {
            errors.push(tf!(
                "Falta {exe} en la carpeta de herramientas.",
                exe = stage.exe()
            ));
        }
    }

    if opts.run_csg && !opts.run_bsp && (opts.run_vis || opts.run_rad) {
        errors.push(
            tr("CSG vuelve a generar el BSP base: activa BSP antes de ejecutar VIS o RAD.")
                .to_string(),
        );
    }
    if (opts.run_csg || opts.run_bsp) && !opts.run_vis && opts.run_rad {
        errors.push(
            tr("CSG/BSP invalidan la visibilidad anterior: activa VIS antes de RAD.").to_string(),
        );
    }

    let work_map = predicted_map(opts);
    let base = work_map.with_extension("");
    let finished_bsp = opts.output_base().map(|dir| {
        dir.join(
            work_map
                .with_extension("bsp")
                .file_name()
                .unwrap_or_default(),
        )
    });
    let bsp_available =
        sibling(&base, "bsp").is_file() || finished_bsp.as_ref().is_some_and(|path| path.is_file());

    if opts.run_bsp && !opts.run_csg {
        let mut missing = Vec::new();
        if !bsp_available {
            missing.push(".bsp".to_string());
        }
        for hull in 0..4 {
            for prefix in ['p', 'b'] {
                let extension = format!("{prefix}{hull}");
                if !sibling(&base, &extension).is_file() {
                    missing.push(format!(".{extension}"));
                }
            }
        }
        if !sibling(&base, "hsz").is_file() {
            missing.push(".hsz".to_string());
        }
        if !missing.is_empty() {
            errors.push(tf!(
                "Para saltar CSG y ejecutar BSP faltan estos intermedios: {files}.",
                files = missing.join(", ")
            ));
        }
    }
    if opts.run_vis && !opts.run_bsp {
        let mut missing = Vec::new();
        if !bsp_available {
            missing.push(".bsp");
        }
        if !sibling(&base, "prt").is_file() {
            missing.push(".prt");
        }
        if !missing.is_empty() {
            errors.push(tf!(
                "Para saltar BSP y ejecutar VIS faltan: {files}.",
                files = missing.join(", ")
            ));
        }
    }
    if opts.run_rad && !opts.run_bsp && !opts.run_vis && !bsp_available {
        errors.push(tr("Para ejecutar solo RAD falta el .bsp anterior.").to_string());
    }
    errors
}

impl CompilePlan {
    pub fn new(mut opts: Options, mod_dir: Option<PathBuf>) -> Result<Self, Vec<String>> {
        opts.normalize_paths();
        let errors = validation_errors(&opts);
        if !errors.is_empty() {
            return Err(errors);
        }
        let map = predicted_map(&opts);
        let (mod_dir, local_models) = rad_model_dir(&opts, mod_dir.as_deref());
        let commands = commands_for(&opts, &map, mod_dir.as_deref());
        Ok(Self {
            opts,
            mod_dir,
            local_models,
            commands,
        })
    }

    /// Human-readable representation of exactly the same argv and working
    /// directory that execution uses. WAD resolution is explicitly marked as
    /// conditional because that file is produced only after inspecting the map.
    pub fn preview(opts: &Options, mod_dir: Option<&Path>) -> String {
        let mut normalized = opts.clone();
        normalized.normalize_paths();
        let map = predicted_map(&normalized);
        let (mod_dir, _) = rad_model_dir(&normalized, mod_dir);
        let commands = commands_for(&normalized, &map, mod_dir.as_deref());
        let mut out = String::new();
        for command in commands {
            out.push_str(&command.display());
            if command.stage == Stage::Csg && normalized.will_resolve_wads() {
                out.push_str(tr(
                    "  # + -wadcfgfile resdhlt-wads.cfg si se resuelven WADs",
                ));
            }
            out.push('\n');
        }
        out
    }
}

impl PlannedCommand {
    fn display(&self) -> String {
        let mut parts = vec![quote_arg(&self.exe.display().to_string())];
        parts.extend(self.args.iter().map(|arg| quote_arg(arg)));
        parts.push(quote_arg(&self.target.display().to_string()));
        let command = parts.join(" ");
        match &self.work_dir {
            Some(dir) => format!("[{}] {command}", dir.display()),
            None => command,
        }
    }
}

fn quote_arg(arg: &str) -> String {
    if !arg.is_empty() && !arg.chars().any(|c| c.is_whitespace() || c == '"') {
        return arg.to_string();
    }
    let mut quoted = String::from("\"");
    let mut slashes = 0usize;
    for ch in arg.chars() {
        if ch == '\\' {
            slashes += 1;
        } else if ch == '"' {
            quoted.push_str(&"\\".repeat(slashes * 2 + 1));
            quoted.push('"');
            slashes = 0;
        } else {
            quoted.push_str(&"\\".repeat(slashes));
            slashes = 0;
            quoted.push(ch);
        }
    }
    quoted.push_str(&"\\".repeat(slashes * 2));
    quoted.push('"');
    quoted
}

#[cfg(windows)]
fn hide_console(cmd: &mut Command) {
    use std::os::windows::process::CommandExt;
    // CREATE_NO_WINDOW: the tools are console programs, and without this each
    // stage flashes a console window over the GUI.
    cmd.creation_flags(0x0800_0000);
}

#[cfg(not(windows))]
fn hide_console(_cmd: &mut Command) {}

#[cfg(windows)]
fn kill_process_tree(child: &mut std::process::Child) {
    // Some tools may start helpers. `Child::kill` only terminates the direct
    // process on Windows, while taskkill /T also removes its descendants.
    let mut cmd = Command::new("taskkill");
    cmd.args(["/PID", &child.id().to_string(), "/T", "/F"]);
    hide_console(&mut cmd);
    let _ = cmd.status();
    let _ = child.kill();
}

#[cfg(not(windows))]
fn kill_process_tree(child: &mut std::process::Child) {
    let _ = child.kill();
}

/// Name of the generated WAD list. It is written next to the map being
/// compiled and passed to CSG as `-wadcfgfile`, which makes CSG ignore the
/// map's own `wad` key.
pub const WAD_CFG_NAME: &str = "resdhlt-wads.cfg";

/// CSG refuses to load more than MAX_WADPATHS (`src/sdhlt/sdHLCSG/wadpath.h`,
/// raised in this fork from 128 to 512) and errors out with "too many wad
/// files" instead of ignoring the excess. A few slots are left spare, and the
/// number stays under the old 128 only if you pair this GUI with old tools —
/// which is why the package ships both together.
const MAX_WADS: usize = 500;

/// The value of the worldspawn `wad` key, if the map has one.
fn wad_key_value(map_text: &str) -> Option<&str> {
    let needle = "\"wad\"";
    let start = map_text.find(needle)?;
    let after_key = start + needle.len();
    let vstart = after_key + map_text[after_key..].find('"')?;
    let vend = vstart + 1 + map_text[vstart + 1..].find('"')?;
    Some(&map_text[vstart + 1..vend])
}

/// Every texture the map actually uses.
///
/// In a .map, each brush face ends with the texture name after its three
/// plane points: `( x y z ) ( x y z ) ( x y z ) TEXNAME [ .. ] [ .. ] 0 1 1`.
/// That is enough to know which WADs are worth loading and which are dead
/// weight.
fn map_textures(map_text: &str) -> HashSet<String> {
    let mut out = HashSet::new();
    for line in map_text.lines() {
        let line = line.trim();
        if !line.starts_with('(') {
            continue;
        }
        let mut closes = 0;
        for (i, tok) in line.split_whitespace().enumerate() {
            if tok == ")" {
                closes += 1;
                if closes == 3 {
                    if let Some(name) = line.split_whitespace().nth(i + 1) {
                        out.insert(name.to_ascii_uppercase());
                    }
                    break;
                }
            }
        }
    }
    out
}

/// The texture names inside a WAD3 file.
///
/// Only the header and the lump directory are read, so scanning a folder of
/// hundreds of WADs costs a couple of seeks each instead of their full size.
fn wad_textures(path: &Path) -> Option<HashSet<String>> {
    use std::io::{Seek, SeekFrom};

    let mut f = std::fs::File::open(path).ok()?;
    let mut header = [0u8; 12];
    f.read_exact(&mut header).ok()?;
    if &header[0..4] != b"WAD3" && &header[0..4] != b"WAD2" {
        return None;
    }
    let count = u32::from_le_bytes(header[4..8].try_into().ok()?) as usize;
    let table = u32::from_le_bytes(header[8..12].try_into().ok()?) as u64;
    if count == 0 || count > 100_000 {
        return None;
    }

    f.seek(SeekFrom::Start(table)).ok()?;
    let mut dir = vec![0u8; count * 32];
    f.read_exact(&mut dir).ok()?;

    let mut out = HashSet::with_capacity(count);
    for entry in dir.as_chunks::<32>().0 {
        let raw = &entry[16..32];
        let end = raw.iter().position(|b| *b == 0).unwrap_or(raw.len());
        if let Ok(name) = std::str::from_utf8(&raw[..end]) {
            out.insert(name.to_ascii_uppercase());
        }
    }
    Some(out)
}

fn is_wad(p: &Path) -> bool {
    p.extension()
        .and_then(|x| x.to_str())
        .map(|x| x.eq_ignore_ascii_case("wad"))
        .unwrap_or(false)
}

/// Identity of a file for dedup purposes: the same WAD reached through two
/// different folders must not be listed twice.
fn canon_key(p: &Path) -> String {
    std::fs::canonicalize(p)
        .map(|c| c.display().to_string())
        .unwrap_or_else(|_| p.display().to_string())
        .to_ascii_lowercase()
}

fn file_key(p: &Path) -> String {
    p.file_name()
        .and_then(|n| n.to_str())
        .unwrap_or_default()
        .to_ascii_lowercase()
}

/// Every .wad under a folder, a few levels deep. Mappers keep their WADs in
/// per-map subfolders more often than not.
fn collect_wads_deep(dir: &Path, depth: usize, out: &mut Vec<PathBuf>) {
    if out.len() > 512 {
        return;
    }
    let Ok(entries) = std::fs::read_dir(dir) else {
        return;
    };
    let mut found: Vec<PathBuf> = Vec::new();
    let mut subdirs: Vec<PathBuf> = Vec::new();
    for e in entries.flatten() {
        let p = e.path();
        if p.is_dir() {
            subdirs.push(p);
        } else if is_wad(&p) {
            found.push(p);
        }
    }
    found.sort();
    subdirs.sort();
    out.append(&mut found);
    if depth > 0 {
        for d in subdirs {
            collect_wads_deep(&d, depth - 1, out);
        }
    }
}

/// Builds the WAD list CSG will actually use.
///
/// A `.map` stores absolute WAD paths from the machine it was built on. They
/// are frequently wrong here: another PC ("/Users/Admin/..."), another drive,
/// or a path with no drive letter at all, which Windows resolves against
/// whatever the current drive happens to be. CSG then dies with "Could not
/// open wad file".
///
/// So every entry of the key is checked, and the broken ones are looked up by
/// file name in the WAD folder, next to the map, and in the tools folder. What
/// cannot be found is reported and skipped instead of killing the compile.
///
/// `map` is the file the tools will read, which with an output folder is a copy
/// somewhere else entirely; the WADs live next to the *source*, so both folders
/// are searched.
fn resolve_wads(opts: &Options, map: &Path, tx: &Sender<Msg>) -> Vec<PathBuf> {
    let tools = Path::new(opts.tools_dir.trim());

    // Folders that may hold a WAD, most specific first.
    let mut search: Vec<(PathBuf, usize)> = Vec::new();
    if !opts.wad_dir.trim().is_empty() {
        search.push((PathBuf::from(opts.wad_dir.trim()), 3));
    }
    if let Some(parent) = Path::new(opts.map_path.trim()).parent() {
        search.push((parent.to_path_buf(), 1));
    }
    if let Some(parent) = map.parent() {
        search.push((parent.to_path_buf(), 1));
    }

    // Everything we could substitute a broken entry with, indexed by file name.
    let mut pool: Vec<PathBuf> = Vec::new();
    for (dir, depth) in &search {
        collect_wads_deep(dir, *depth, &mut pool);
    }
    collect_wads_deep(tools, 0, &mut pool);

    let mut index: HashMap<String, PathBuf> = HashMap::new();
    for p in &pool {
        index.entry(file_key(p)).or_insert_with(|| p.clone());
    }

    let mut out: Vec<PathBuf> = Vec::new();
    let mut seen: HashSet<String> = HashSet::new();
    let push = |out: &mut Vec<PathBuf>, seen: &mut HashSet<String>, p: PathBuf| {
        if seen.insert(canon_key(&p)) {
            out.push(p);
        }
    };

    let map_text = std::fs::read_to_string(map).unwrap_or_default();
    let entries: Vec<String> = wad_key_value(&map_text)
        .unwrap_or("")
        .split(';')
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty())
        .collect();

    let mut kept = 0usize;
    let mut fixed = 0usize;
    let mut missing: Vec<String> = Vec::new();
    for entry in &entries {
        let path = PathBuf::from(entry.replace('/', "\\"));
        if path.is_file() {
            kept += 1;
            push(&mut out, &mut seen, path);
            continue;
        }
        match index.get(&file_key(&path)) {
            Some(found) => {
                fixed += 1;
                push(&mut out, &mut seen, found.clone());
            }
            None => missing.push(
                path.file_name()
                    .and_then(|n| n.to_str())
                    .unwrap_or(entry)
                    .to_string(),
            ),
        }
    }

    // sdhlt.wad holds the tool textures (NULL, HINT, SKIP, BEVELHINT...) and a
    // compile fails without it, so it goes in before anything optional.
    let tool_wad = tools.join("sdhlt.wad");
    if tool_wad.is_file() {
        push(&mut out, &mut seen, tool_wad);
    } else {
        let _ = tx.send(Msg::Line(
            LineKind::Warning,
            tf!(
                "No encontré sdhlt.wad en {dir}. Sin él fallan las texturas de \
                 herramienta (NULL, HINT, SKIP).",
                dir = tools.display()
            ),
        ));
    }

    // What the map needs is often in a WAD it never listed: typically the one
    // sitting next to it with the map's own name. Rather than dumping the whole
    // folder in (CSG stops at MAX_WADPATHS, and a folder of hundreds would be
    // cut off alphabetically), the missing textures decide: each candidate is
    // opened, and only the ones that actually supply something still missing
    // make the list.
    let extra_before = out.len();
    let wanted = map_textures(&map_text);
    let mut uncovered: HashSet<String> = wanted.clone();
    for w in &out {
        if let Some(have) = wad_textures(w) {
            uncovered.retain(|t| !have.contains(t));
        }
    }

    if !uncovered.is_empty() && !wanted.is_empty() {
        let _ = tx.send(Msg::Line(
            LineKind::Command,
            tf!(
                "Faltan {missing} texturas. Reviso {wads} .wad de tus carpetas para ver \
                 cuáles las tienen.",
                missing = uncovered.len(),
                wads = pool.len()
            ),
        ));

        // Score every candidate once, then take the most useful first. A WAD
        // that covers nothing is never loaded, however close to the map it sits.
        let mut scored: Vec<(usize, PathBuf, HashSet<String>)> = Vec::new();
        for p in &pool {
            if seen.contains(&canon_key(p)) {
                continue;
            }
            if let Some(have) = wad_textures(p) {
                let hits = uncovered.iter().filter(|t| have.contains(*t)).count();
                if hits > 0 {
                    scored.push((hits, p.clone(), have));
                }
            }
        }
        scored.sort_by_key(|entry| std::cmp::Reverse(entry.0));

        for (_, path, have) in scored {
            if uncovered.is_empty() || out.len() >= MAX_WADS {
                break;
            }
            let hits = uncovered.iter().filter(|t| have.contains(*t)).count();
            if hits == 0 {
                continue; // an earlier pick already covered it
            }
            uncovered.retain(|t| !have.contains(t));
            let _ = tx.send(Msg::Line(
                LineKind::Command,
                tf!(
                    "  + {wad} ({hits} texturas)",
                    wad = path.file_name().and_then(|n| n.to_str()).unwrap_or("?"),
                    hits
                ),
            ));
            push(&mut out, &mut seen, path);
        }
    }
    let extra = out.len() - extra_before;

    // The referenced WADs alone can already exceed the limit on a map that
    // lists dozens; trimming here beats CSG dying with "too many wad files".
    let dropped = out.len().saturating_sub(MAX_WADS);
    if dropped > 0 {
        out.truncate(MAX_WADS);
        let _ = tx.send(Msg::Line(
            LineKind::Warning,
            tf!(
                "La lista pasaba el límite de {max} WADs de CSG: dejé fuera los \
                 últimos {dropped}. Si falta alguna textura, apunta la carpeta de WADs a \
                 algo más chico.",
                max = MAX_WADS,
                dropped
            ),
        ));
    }

    let _ = tx.send(Msg::Line(
        LineKind::Command,
        tf!(
            "WADs: {kept} del mapa correctos, {fixed} reubicados, {extra} extra de las \
             carpetas buscadas, {missing} sin encontrar",
            kept,
            fixed,
            extra,
            missing = missing.len()
        ),
    ));
    // A listed WAD that is nowhere to be found is not a problem in itself: what
    // matters is whether its textures turn up in another one. That verdict
    // comes below, once coverage is known, so these stay informational.
    for m in &missing {
        let note = if m.eq_ignore_ascii_case("zhlt.wad") || m.eq_ignore_ascii_case("sdhlt.wad") {
            tr(" (normal: sus texturas de herramienta están en sdhlt.wad)")
        } else {
            ""
        };
        let _ = tx.send(Msg::Line(
            LineKind::Command,
            tf!(
                "{m} no está en tus carpetas; busco sus texturas en otros .wad{note}",
                m,
                note
            ),
        ));
    }
    if !missing.is_empty() {
        let dirs: Vec<String> = search
            .iter()
            .map(|(d, _)| d.display().to_string())
            .collect();
        let _ = tx.send(Msg::Line(
            LineKind::Command,
            tf!("Busqué .wad en: {dirs}", dirs = dirs.join(" | ")),
        ));
        if pool.is_empty() {
            let _ = tx.send(Msg::Line(
                LineKind::Warning,
                tr(
                    "No hay ningún .wad en esas carpetas. Indica la carpeta de WADs donde \
                    tengas los del mapa.",
                )
                .to_string(),
            ));
        }
    }

    // The verdict, last so it is the line left on screen: whether some listed
    // WAD went missing is noise next to whether the textures are covered.
    if wanted.is_empty() {
        let _ = tx.send(Msg::Line(
            LineKind::Warning,
            tr(
                "No pude leer las texturas del .map, así que no puedo comprobar la lista de \
                WADs por adelantado.",
            )
            .to_string(),
        ));
    } else if uncovered.is_empty() {
        let _ = tx.send(Msg::Line(
            LineKind::Success,
            tf!(
                "Las {textures} texturas del mapa están cubiertas por {wads} .wad. No falta \
                 ninguna.",
                textures = wanted.len(),
                wads = out.len()
            ),
        ));
    } else {
        let mut names: Vec<&String> = uncovered.iter().collect();
        names.sort();
        let shown: Vec<&str> = names.iter().take(6).map(|s| s.as_str()).collect();
        let _ = tx.send(Msg::Line(
            LineKind::Error,
            tf!(
                "Faltan {count} texturas y ningún .wad tuyo las tiene: {names}. CSG va a \
                 fallar; hace falta conseguir el .wad que las contenga.",
                count = names.len(),
                names = format!(
                    "{}{}",
                    shown.join(", "),
                    if names.len() > shown.len() {
                        ", ..."
                    } else {
                        ""
                    }
                )
            ),
        ));
    }

    out
}

/// Writes the list where CSG expects it and returns the file name to pass as
/// `-wadcfgfile`.
///
/// The bare name is enough: CSG looks for it next to the map first, and that is
/// exactly where it is written.
fn write_wad_cfg(dir: &Path, wads: &[PathBuf]) -> std::io::Result<String> {
    let mut text = String::from("// Generado por ReSDHLT GUI. Se regenera en cada compilación.\n");
    for w in wads {
        text.push('"');
        text.push_str(&w.display().to_string());
        text.push_str("\"\n");
    }
    std::fs::write(dir.join(WAD_CFG_NAME), text)?;
    Ok(WAD_CFG_NAME.to_string())
}

#[derive(Debug)]
struct WorkspaceLock {
    file: File,
}

impl Drop for WorkspaceLock {
    fn drop(&mut self) {
        let _ = FileExt::unlock(&self.file);
    }
}

fn acquire_workspace_lock(opts: &Options) -> Result<WorkspaceLock, String> {
    let source = PathBuf::from(opts.map_path.trim());
    let lock_path = if let Some(work_dir) = opts.work_dir() {
        std::fs::create_dir_all(&work_dir).map_err(|error| {
            tf!(
                "no pude crear el workspace {dir}: {error}",
                dir = work_dir.display(),
                error
            )
        })?;
        work_dir.join(".resdhlt.compile.lock")
    } else {
        let parent = source
            .parent()
            .ok_or(tr("el mapa no tiene carpeta padre"))?;
        let stem = source
            .file_stem()
            .and_then(|value| value.to_str())
            .unwrap_or("mapa");
        parent.join(format!(".{stem}.resdhlt.compile.lock"))
    };

    let mut file = OpenOptions::new()
        .create(true)
        .truncate(false)
        .read(true)
        .write(true)
        .open(&lock_path)
        .map_err(|error| {
            tf!(
                "no pude abrir el lock {path}: {error}",
                path = lock_path.display(),
                error
            )
        })?;
    file.try_lock_exclusive().map_err(|_| {
        tf!(
            "ya hay otra compilación usando este workspace: {path}",
            path = lock_path.display()
        )
    })?;
    file.set_len(0)
        .and_then(|_| writeln!(file, "pid={}", std::process::id()))
        .map_err(|error| {
            tf!(
                "no pude escribir el lock {path}: {error}",
                path = lock_path.display(),
                error
            )
        })?;
    Ok(WorkspaceLock { file })
}

/// Decides where the compile happens and puts the .map there.
///
/// Returns the map path the tools should be pointed at. Whenever there is a
/// work folder the source map is copied into it and everything the tools write
/// (.bsp, .prt, logs, the .p0-.p3 intermediates) lands there, leaving the
/// source folder untouched.
fn prepare_workspace(opts: &Options, tx: &Sender<Msg>) -> Option<PathBuf> {
    let src = PathBuf::from(opts.map_path.trim());
    if !src.is_file() {
        let _ = tx.send(Msg::Line(
            LineKind::Error,
            tf!("No encuentro el mapa: {path}", path = src.display()),
        ));
        return None;
    }

    // With organize_output this is <salida>/<proyecto>/intermedios, so the
    // tools scatter their output there and the .bsp gets moved up to
    // <salida>/<proyecto> once the run succeeds. With no output folder it is
    // <carpeta del map>/intermedios and the .bsp goes back beside the source.
    // None means "compile in place", the old behaviour.
    let Some(out_dir) = opts.work_dir() else {
        return Some(src);
    };
    if let Err(e) = std::fs::create_dir_all(&out_dir) {
        let _ = tx.send(Msg::Line(
            LineKind::Error,
            tf!("No pude crear {path}: {e}", path = out_dir.display(), e),
        ));
        return None;
    }

    let name = src.file_name()?;
    let dst = out_dir.join(name);

    // Guard against copying a file onto itself.
    let same = std::fs::canonicalize(&src).ok() == std::fs::canonicalize(&dst).ok() && dst.exists();
    if same {
        return Some(dst);
    }

    // The copy is byte for byte the original: the WAD list is handled with a
    // generated wad.cfg instead of by patching the map.
    if let Err(e) = std::fs::copy(&src, &dst) {
        let _ = tx.send(Msg::Line(
            LineKind::Error,
            tf!("No pude escribir {path}: {e}", path = dst.display(), e),
        ));
        return None;
    }

    let _ = tx.send(Msg::Line(
        LineKind::Command,
        tf!("Compilando en {path}", path = out_dir.display()),
    ));
    Some(dst)
}

/// Finished BSPs are moved out of `intermedios` after a successful run. When a
/// later run starts at BSP, VIS or RAD, seed that workspace with the previous
/// result so skipping an early stage works as advertised.
fn seed_previous_bsp(opts: &Options, map: &Path) -> Result<(), String> {
    if opts.run_csg {
        return Ok(());
    }
    let destination = map.with_extension("bsp");
    if destination.is_file() {
        return Ok(());
    }
    let Some(output) = opts.output_base() else {
        return Ok(());
    };
    let source = output.join(destination.file_name().unwrap_or_default());
    if source == destination || !source.is_file() {
        return Ok(());
    }
    std::fs::copy(&source, &destination)
        .map(|_| ())
        .map_err(|error| {
            tf!(
                "no pude preparar el BSP anterior {source} en {destination}: {error}",
                source = source.display(),
                destination = destination.display(),
                error
            )
        })
}

/// Spawns the compile. Returns immediately; progress arrives on the channel.
pub fn start(plan: CompilePlan) -> Job {
    let (tx, rx) = channel();
    let (control, commands_rx) = channel::<u8>();
    let cancel = Arc::new(AtomicBool::new(false));
    let cancel_thread = cancel.clone();

    let worker = thread::spawn(move || {
        let overall = Instant::now();
        let opts = plan.opts;

        let _workspace_lock = match acquire_workspace_lock(&opts) {
            Ok(lock) => lock,
            Err(error) => {
                let _ = tx.send(Msg::Line(LineKind::Error, error));
                let _ = tx.send(Msg::Finished(
                    overall.elapsed().as_secs_f64(),
                    RunOutcome::Failed,
                ));
                return;
            }
        };

        let map = match prepare_workspace(&opts, &tx) {
            Some(m) => m,
            None => {
                let _ = tx.send(Msg::Finished(
                    overall.elapsed().as_secs_f64(),
                    RunOutcome::Failed,
                ));
                return;
            }
        };
        if let Err(error) = seed_previous_bsp(&opts, &map) {
            let _ = tx.send(Msg::Line(LineKind::Error, error));
            let _ = tx.send(Msg::Finished(
                overall.elapsed().as_secs_f64(),
                RunOutcome::Failed,
            ));
            return;
        }
        let base = map.with_extension("");
        let work_dir = map.parent().map(|p| p.to_path_buf());

        // WAD list for CSG. Written next to the map and passed as -wadcfgfile,
        // which makes CSG use it instead of the map's own (often broken) key.
        let mut wad_cfg: Option<String> = None;
        if opts.auto_wads && opts.run_csg {
            let wads = resolve_wads(&opts, &map, &tx);
            if wads.is_empty() {
                let _ = tx.send(Msg::Line(
                    LineKind::Warning,
                    tr("No pude resolver ningún .wad; se usa la lista del mapa tal cual.")
                        .to_string(),
                ));
            } else if let Some(dir) = &work_dir {
                match write_wad_cfg(dir, &wads) {
                    Ok(name) => wad_cfg = Some(name),
                    Err(e) => {
                        let _ = tx.send(Msg::Line(
                            LineKind::Warning,
                            tf!("No pude escribir {path}: {e}", path = WAD_CFG_NAME, e),
                        ));
                    }
                }
            }
        }

        let mut all_ok = true;
        let mut cancelled = false;

        // Rebuild only to account for the canonical workspace returned after
        // its directories and source copy were prepared. It uses the exact
        // same builder as `CompilePlan::new` and `preview`.
        let commands = if map == predicted_map(&opts) {
            plan.commands
        } else {
            commands_for(&opts, &map, plan.mod_dir.as_deref())
        };

        for command in commands {
            let stage = command.stage;
            if cancel_thread.load(Ordering::SeqCst) {
                let _ = tx.send(Msg::Line(
                    LineKind::Warning,
                    tr("Cancelado por el usuario.").to_string(),
                ));
                all_ok = false;
                cancelled = true;
                break;
            }

            let mut args = command.args;
            if stage == Stage::Csg {
                if let Some(cfg) = &wad_cfg {
                    args.push("-wadcfgfile".to_string());
                    args.push(cfg.clone());
                }
            }

            if stage == Stage::Rad && plan.local_models {
                if let Some(dir) = &plan.mod_dir {
                    let _ = tx.send(Msg::Line(
                        LineKind::Normal,
                        tf!(
                            "RAD usará los modelos del proyecto en {path}.",
                            path = dir.display()
                        ),
                    ));
                }
            }
            let _ = tx.send(Msg::StageStart(stage));
            let _ = tx.send(Msg::Line(
                LineKind::Command,
                format!(
                    "{} {} {}",
                    quote_arg(&command.exe.display().to_string()),
                    args.iter()
                        .map(|a| quote_arg(a))
                        .collect::<Vec<_>>()
                        .join(" "),
                    quote_arg(&command.target.display().to_string())
                ),
            ));

            let mut cmd = Command::new(&command.exe);
            cmd.args(&args)
                .arg(&command.target)
                .stdout(Stdio::piped())
                .stderr(Stdio::piped());
            if stage == Stage::Rad {
                // Only a supporting GPU kernel advertises pause readiness.
                // Older binaries and CPU fallback never show a dead button.
                cmd.env("RESDHLT_GUI_PAUSE", "1").stdin(Stdio::piped());
            }
            if let Some(dir) = &command.work_dir {
                cmd.current_dir(dir);
            }
            hide_console(&mut cmd);

            let started = Instant::now();
            let mut child = match cmd.spawn() {
                Ok(c) => c,
                Err(e) => {
                    let _ = tx.send(Msg::Line(
                        LineKind::Error,
                        tf!(
                            "No pude ejecutar {exe}: {e}",
                            exe = command.exe.display(),
                            e
                        ),
                    ));
                    all_ok = false;
                    break;
                }
            };

            // Drain both pipes concurrently, or a full stderr buffer can block
            // the child while we are still reading stdout.
            let out = child.stdout.take();
            let err = child.stderr.take();
            let tx_out = tx.clone();
            let tx_err = tx.clone();
            let h_out = out.map(move |s| thread::spawn(move || pump(s, &tx_out, false)));
            let h_err =
                err.map(move |s| thread::spawn(move || pump(s, &tx_err, stage == Stage::Rad)));

            let status = loop {
                if cancel_thread.load(Ordering::SeqCst) {
                    kill_process_tree(&mut child);
                    cancelled = true;
                } else if let Ok(byte) = commands_rx.try_recv() {
                    if let Some(input) = child.stdin.as_mut() {
                        if input.write_all(&[byte]).is_err() {
                            child.stdin.take();
                            let _ = tx.send(Msg::Lighting(Pause::Unavailable));
                        }
                    }
                }
                match child.try_wait() {
                    Ok(Some(st)) => break Some(st),
                    Ok(None) => thread::sleep(std::time::Duration::from_millis(40)),
                    Err(_) => {
                        kill_process_tree(&mut child);
                        break None;
                    }
                }
            };
            child.stdin.take();

            if let Some(h) = h_out {
                let _ = h.join();
            }
            if let Some(h) = h_err {
                let _ = h.join();
            }

            let secs = started.elapsed().as_secs_f64();
            let ok = !cancelled && status.map(|s| s.success()).unwrap_or(false);
            let _ = tx.send(Msg::StageDone(stage, secs, ok));

            if !ok {
                all_ok = false;
                if cancelled {
                    let _ = tx.send(Msg::Line(
                        LineKind::Warning,
                        tf!("{stage} cancelado por el usuario.", stage = stage.name()),
                    ));
                } else {
                    let _ = tx.send(Msg::Line(
                        LineKind::Error,
                        tf!(
                            "{stage} terminó con error{detail}. Se detiene aquí.",
                            stage = stage.name(),
                            detail = exit_detail(status.and_then(|s| s.code()))
                        ),
                    ));
                }
                break;
            }
        }

        if all_ok {
            let mut bsp = sibling(&base, "bsp");

            // The .bsp is the only thing worth keeping in plain sight, so it
            // moves up out of the scratch folder and everything else stays
            // behind.
            if opts.organize_output {
                if let Some(dest_dir) = opts.output_base() {
                    if bsp.is_file() && Some(dest_dir.as_path()) != bsp.parent() {
                        let dest = dest_dir.join(bsp.file_name().unwrap_or_default());
                        let moved = std::fs::rename(&bsp, &dest).or_else(|_| {
                            // rename fails across volumes; copying is the fallback.
                            std::fs::copy(&bsp, &dest).and_then(|_| std::fs::remove_file(&bsp))
                        });
                        match moved {
                            Ok(()) => bsp = dest,
                            Err(e) => {
                                let _ = tx.send(Msg::Line(
                                    LineKind::Warning,
                                    tf!(
                                        "No pude mover el .bsp a {dest}: {e}. Queda en {bsp}.",
                                        dest = dest_dir.display(),
                                        e,
                                        bsp = bsp.display()
                                    ),
                                ));
                            }
                        }
                    }
                }
            }

            if bsp.is_file() {
                let size = std::fs::metadata(&bsp).map(|m| m.len()).unwrap_or(0);
                let _ = tx.send(Msg::Line(
                    LineKind::Success,
                    tf!(
                        "Listo: {bsp} ({size} MB)",
                        bsp = bsp.display(),
                        size = format!("{:.1}", size as f64 / 1e6)
                    ),
                ));
            } else {
                let _ = tx.send(Msg::Line(
                    LineKind::Success,
                    tr("Compilación terminada.").to_string(),
                ));
            }
        }
        let outcome = if cancelled {
            RunOutcome::Cancelled
        } else if all_ok {
            RunOutcome::Succeeded
        } else {
            RunOutcome::Failed
        };
        let _ = tx.send(Msg::Finished(overall.elapsed().as_secs_f64(), outcome));
    });

    Job {
        rx,
        cancel,
        control,
        pause: Cell::new(Pause::Unavailable),
        worker: Some(worker),
    }
}

#[cfg(test)]
#[allow(clippy::field_reassign_with_default)]
mod tests {
    use super::*;

    #[test]
    fn gpu_pause_requires_ack_and_preserves_cancel() {
        let (tx, rx) = channel();
        let (control, commands) = channel();
        let job = Job {
            rx,
            control,
            pause: Cell::new(Pause::Unavailable),
            cancel: Arc::new(AtomicBool::new(false)),
            worker: None,
        };
        job.toggle_pause();
        assert!(commands.try_recv().is_err());
        let update = |event: &str| {
            pump(event.as_bytes(), &tx, true);
            let Msg::Lighting(mode) = job.rx.try_recv().unwrap() else {
                panic!("missing GPU acknowledgement")
            };
            job.pause.set(mode);
        };
        update("[ReSDHLT] ready\r\n");
        job.toggle_pause();
        job.toggle_pause();
        assert_eq!(commands.try_recv().unwrap(), b'P');
        assert!(commands.try_recv().is_err());
        assert_eq!(job.pause.get(), Pause::Pausing);
        update("[ReSDHLT] paused\n");
        job.toggle_pause();
        assert_eq!(commands.try_recv().unwrap(), b'R');
        update("[ReSDHLT] resumed\n");
        assert_eq!(job.pause.get(), Pause::Running);
        update("[ReSDHLT] done\n");
        assert_eq!(job.pause.get(), Pause::Unavailable);
        job.cancel();
        assert!(job.cancel.load(Ordering::SeqCst));
        pump(b"[ReSDHLT] ready\n".as_slice(), &tx, false);
        assert!(matches!(job.rx.try_recv(), Ok(Msg::Line(_, _))));
    }

    #[test]
    fn validation_rejects_an_empty_pipeline_and_missing_tools() {
        let mut options = Options::default();
        options.run_csg = false;
        options.run_bsp = false;
        options.run_vis = false;
        options.run_rad = false;
        let errors = validation_errors(&options);
        assert!(errors
            .iter()
            .any(|error| error.contains("al menos una etapa")));

        options.run_rad = true;
        options.tools_dir = std::env::temp_dir()
            .join("resdhlt-no-tools")
            .display()
            .to_string();
        let errors = validation_errors(&options);
        assert!(errors.iter().any(|error| error.contains("sdHLRAD")));
    }

    #[test]
    fn plan_preview_uses_real_stage_targets_and_quotes_paths() {
        let root = std::env::temp_dir().join(format!("resdhlt plan test {}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let tools = root.join("tools");
        let output = root.join("output");
        std::fs::create_dir_all(&tools).unwrap();
        std::fs::create_dir_all(&output).unwrap();
        let map = root.join("map with spaces.map");
        std::fs::write(&map, "{}").unwrap();
        for stage in STAGES {
            std::fs::write(tools.join(format!("{}.exe", stage.exe())), "").unwrap();
        }

        let mut options = Options::default();
        options.map_path = format!("  {}  ", map.display());
        options.tools_dir = tools.display().to_string();
        options.output_dir = output.display().to_string();
        options.project_name = "test".to_string();
        options.rad_extra = r#"-lights "C:\My Maps\custom.rad""#.to_string();

        let plan = CompilePlan::new(options.clone(), None).unwrap();
        assert_eq!(plan.commands.len(), 4);
        assert!(plan.commands[0]
            .target
            .extension()
            .is_some_and(|ext| ext == "map"));
        assert!(plan.commands[1]
            .target
            .extension()
            .is_some_and(|ext| ext == "bsp"));
        let preview = CompilePlan::preview(&options, None);
        assert!(preview.contains("map with spaces.map\""), "{preview}");
        assert!(preview.contains("\"C:\\My Maps\\custom.rad\""), "{preview}");
        assert!(!preview.contains("-moddir"), "{preview}");

        // RAD reads the .mdl files from the game; the extra parameters still win
        let game = Path::new(r"C:\Juegos\Half-Life\cstrike");
        let preview = CompilePlan::preview(&options, Some(game));
        let rad = preview.lines().last().unwrap();
        let moddir = rad
            .find(r#"-moddir C:\Juegos\Half-Life\cstrike"#)
            .expect(rad);
        assert!(moddir < rad.find("-lights").unwrap(), "{rad}");

        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn rad_discovers_models_relative_to_source_and_respects_overrides() {
        let root =
            std::env::temp_dir().join(format!("resdhlt local models {}", std::process::id()));
        let source = root.join("fuente").join("map.map");
        let local = root.join("cstrike");
        let model = local.join("models/test/props.mdl");
        let tools = root.join("tools");
        for dir in [source.parent().unwrap(), model.parent().unwrap(), &tools] {
            std::fs::create_dir_all(dir).unwrap();
        }
        for stage in STAGES {
            std::fs::write(tools.join(format!("{}.exe", stage.exe())), "").unwrap();
        }
        std::fs::write(&model, "").unwrap();
        std::fs::write(&source, b"{\n\"model\" \"models/test/props.mdl\"\n}\n").unwrap();
        let mut opts = Options::default();
        opts.map_path = source.display().to_string();
        opts.output_dir = root.join("output").display().to_string();
        opts.tools_dir = tools.display().to_string();
        let plan = CompilePlan::new(opts.clone(), None).unwrap();
        assert!(plan.local_models);
        assert_eq!(plan.mod_dir.as_deref(), Some(local.as_path()));
        let preview = CompilePlan::preview(&opts, None);
        assert_eq!(
            preview.lines().last().unwrap(),
            plan.commands.last().unwrap().display()
        );
        assert_eq!(preview.matches("-moddir").count(), 1);

        let game = root.join("game");
        std::fs::create_dir_all(&game).unwrap();
        assert_eq!(
            rad_model_dir(&opts, Some(&game)),
            (Some(game.clone()), false)
        );
        opts.rad_extra = r#"-MODDIR "my own folder""#.into();
        let explicit = CompilePlan::preview(&opts, Some(&game));
        assert_eq!(explicit.to_ascii_lowercase().matches("-moddir").count(), 1);
        assert!(explicit.contains(r#"-MODDIR "my own folder""#));

        std::fs::write(&source,b"\"model\" \"models/test/missing.mdl\"\n\"model\" \"../cstrike/models/test/props.mdl\"\n").unwrap();
        assert!(local_model_dir(&source).is_none());
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn exit_detail_names_crashes_and_plain_codes() {
        assert_eq!(exit_detail(None), "");
        assert_eq!(exit_detail(Some(1)), " (código 1)");
        assert_eq!(
            exit_detail(Some(-1073741819)),
            " (código 0xC0000005: se cerró por un acceso inválido a memoria)"
        );
    }

    #[test]
    fn dotted_map_names_keep_their_dot() {
        let map = Path::new(r"C:\maps\pl_2.1.map");
        let base = map.with_extension("");
        assert_eq!(sibling(&base, "bsp"), Path::new(r"C:\maps\pl_2.1.bsp"));
        assert_eq!(sibling(&base, "p0"), Path::new(r"C:\maps\pl_2.1.p0"));
        let commands = commands_for(&Options::default(), map, None);
        assert!(commands
            .iter()
            .filter(|command| command.stage != Stage::Csg)
            .all(|command| command.target == Path::new(r"C:\maps\pl_2.1.bsp")));
    }

    #[test]
    fn display_quoting_handles_spaces_quotes_and_trailing_slashes() {
        assert_eq!(quote_arg("plain"), "plain");
        assert_eq!(quote_arg("two words"), "\"two words\"");
        assert_eq!(quote_arg(""), "\"\"");
        assert_eq!(
            quote_arg("C:\\folder with space\\"),
            "\"C:\\folder with space\\\\\""
        );
    }

    #[test]
    fn rad_only_reuses_the_finished_bsp_from_the_project_folder() {
        let root =
            std::env::temp_dir().join(format!("resdhlt-rad-only-plan-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let tools = root.join("tools");
        let source = root.join("source");
        let output = root.join("output");
        std::fs::create_dir_all(&tools).unwrap();
        std::fs::create_dir_all(&source).unwrap();
        std::fs::write(tools.join("sdHLRAD.exe"), "").unwrap();
        let map = source.join("night map.map");
        std::fs::write(&map, "{}").unwrap();

        let options = Options {
            map_path: map.display().to_string(),
            tools_dir: tools.display().to_string(),
            output_dir: output.display().to_string(),
            project_name: "night".to_string(),
            run_csg: false,
            run_bsp: false,
            run_vis: false,
            run_rad: true,
            ..Options::default()
        };
        let finished = options.output_base().unwrap().join("night map.bsp");
        std::fs::create_dir_all(finished.parent().unwrap()).unwrap();
        std::fs::write(&finished, "bsp").unwrap();
        assert!(validation_errors(&options).is_empty());

        let work_map = prepare_workspace(&options, &channel().0).unwrap();
        seed_previous_bsp(&options, &work_map).unwrap();
        assert_eq!(
            std::fs::read_to_string(work_map.with_extension("bsp")).unwrap(),
            "bsp"
        );
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn only_one_compile_can_own_a_workspace() {
        let root =
            std::env::temp_dir().join(format!("resdhlt-workspace-lock-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        let map = root.join("locked.map");
        std::fs::write(&map, "{}").unwrap();
        let options = Options {
            map_path: map.display().to_string(),
            organize_output: false,
            ..Options::default()
        };

        let first = acquire_workspace_lock(&options).unwrap();
        let error = acquire_workspace_lock(&options).unwrap_err();
        assert!(error.contains("otra compilación"), "{error}");
        drop(first);
        assert!(acquire_workspace_lock(&options).is_ok());
        let _ = std::fs::remove_dir_all(&root);
    }

    /// A WAD3 file holding the given texture names. Only the header and lump
    /// directory are written, which is all the selection code reads.
    fn fake_wad(path: &Path, textures: &[&str]) {
        let mut bytes: Vec<u8> = Vec::new();
        bytes.extend_from_slice(b"WAD3");
        bytes.extend_from_slice(&(textures.len() as u32).to_le_bytes());
        bytes.extend_from_slice(&12u32.to_le_bytes()); // directory starts right here
        for name in textures {
            bytes.extend_from_slice(&0u32.to_le_bytes()); // filepos
            bytes.extend_from_slice(&0u32.to_le_bytes()); // disksize
            bytes.extend_from_slice(&0u32.to_le_bytes()); // size
            bytes.push(0x43); // type: miptex
            bytes.push(0); // compression
            bytes.extend_from_slice(&[0, 0]); // padding
            let mut field = [0u8; 16];
            let raw = name.as_bytes();
            field[..raw.len().min(15)].copy_from_slice(&raw[..raw.len().min(15)]);
            bytes.extend_from_slice(&field);
        }
        std::fs::write(path, bytes).unwrap();
    }

    /// A worldspawn with the given wad key and one brush whose faces use the
    /// given textures.
    fn fake_map(wad_key: &str, textures: &[&str]) -> String {
        let mut s = format!("{{\n\"classname\" \"worldspawn\"\n\"wad\" \"{wad_key}\"\n{{\n");
        for t in textures {
            s.push_str(&format!(
                "( -64 -64 -16 ) ( -64 -63 -16 ) ( -64 -64 -15 ) {t} [ 0 1 0 0 ] \
                 [ 0 0 -1 0 ] 0 1 1\n"
            ));
        }
        s.push_str("}\n}\n");
        s
    }

    /// A map from another machine: one WAD reachable under a different path, one
    /// gone for good. The first must be relocated by file name, the second
    /// reported and dropped, and sdhlt.wad added.
    #[test]
    fn relocates_wads_from_another_machine() {
        let root = std::env::temp_dir().join(format!("resdhlt_wadtest_{}", std::process::id()));
        let wads = root.join("wads").join("ar_azteca");
        let tools = root.join("tools");
        std::fs::create_dir_all(&wads).unwrap();
        std::fs::create_dir_all(&tools).unwrap();
        std::fs::write(wads.join("ar_azteca.wad"), b"x").unwrap();
        std::fs::write(tools.join("sdhlt.wad"), b"x").unwrap();

        let map = root.join("ar_azteca.map");
        std::fs::write(
            &map,
            "{\n\"classname\" \"worldspawn\"\n\
             \"wad\" \"/Users/Admin/Documents/Mapping/Mapas/ar_azteca/ar_azteca.wad;\
             /Users/Admin/Documents/Mapping/WADS/zgaminglogos.wad\"\n}\n",
        )
        .unwrap();

        let mut opts = Options::default();
        opts.map_path = map.display().to_string();
        opts.tools_dir = tools.display().to_string();
        opts.wad_dir = root.join("wads").display().to_string();

        let (tx, rx) = channel();
        let found = resolve_wads(&opts, &map, &tx);
        drop(tx);

        let names: Vec<String> = found.iter().map(|p| file_key(p)).collect();
        assert!(names.contains(&"ar_azteca.wad".to_string()), "{names:?}");
        assert!(names.contains(&"sdhlt.wad".to_string()), "{names:?}");
        assert!(
            !names.contains(&"zgaminglogos.wad".to_string()),
            "{names:?}"
        );

        // The one that cannot be found is reported, not swallowed. It is not a
        // warning on its own: only uncovered textures earn that.
        let reported = rx
            .try_iter()
            .any(|m| matches!(m, Msg::Line(_, t) if t.contains("zgaminglogos.wad")));
        assert!(reported);

        // And the generated cfg quotes every path, one per line.
        let name = write_wad_cfg(&root, &found).unwrap();
        let text = std::fs::read_to_string(root.join(&name)).unwrap();
        assert!(text.contains("ar_azteca.wad\""));

        std::fs::remove_dir_all(&root).ok();
    }

    /// With an output folder the tools read a copy elsewhere, but the WADs sit
    /// next to the source map. That folder must still be searched, including
    /// the common case of a WAD the map never listed at all.
    #[test]
    fn finds_wads_next_to_the_source_map() {
        let root = std::env::temp_dir().join(format!("resdhlt_wadsrc_{}", std::process::id()));
        let src_dir = root.join("Mapas").join("koth_sandy");
        let out_dir = root.join("Desktop").join("Maps");
        let tools = root.join("tools");
        std::fs::create_dir_all(&src_dir).unwrap();
        std::fs::create_dir_all(&out_dir).unwrap();
        std::fs::create_dir_all(&tools).unwrap();
        fake_wad(&tools.join("sdhlt.wad"), &["NULL", "HINT"]);
        fake_wad(&src_dir.join("koth_sandy.wad"), &["DUSAND", "PARE59"]);

        // The map lists three WADs nobody has, and not its own.
        let text = fake_map(
            "/valve/zhlt.wad;/WADS/texture_map_pack.wad;/WADS/ba_sand.wad",
            &["DUSAND", "PARE59", "NULL"],
        );
        let src_map = src_dir.join("koth_sandy.map");
        let work_map = out_dir.join("koth_sandy.map");
        std::fs::write(&src_map, &text).unwrap();
        std::fs::write(&work_map, &text).unwrap();

        let mut opts = Options::default();
        opts.map_path = src_map.display().to_string();
        opts.output_dir = out_dir.display().to_string();
        opts.tools_dir = tools.display().to_string();

        let (tx, _rx) = channel();
        let found = resolve_wads(&opts, &work_map, &tx);
        let names: Vec<String> = found.iter().map(|p| file_key(p)).collect();
        assert!(names.contains(&"koth_sandy.wad".to_string()), "{names:?}");
        assert!(names.contains(&"sdhlt.wad".to_string()), "{names:?}");

        std::fs::remove_dir_all(&root).ok();
    }

    /// The point of the whole thing: a folder with a thousand WADs, of which
    /// exactly two hold what the map uses. Those two must come out, and nothing
    /// else, however alphabetically lucky the decoys are.
    #[test]
    fn picks_only_the_wads_that_hold_the_textures() {
        let root = std::env::temp_dir().join(format!("resdhlt_wadpick_{}", std::process::id()));
        let wads = root.join("wads");
        let tools = root.join("tools");
        std::fs::create_dir_all(&wads).unwrap();
        std::fs::create_dir_all(&tools).unwrap();
        fake_wad(&tools.join("sdhlt.wad"), &["NULL", "HINT", "SKIP"]);

        for i in 0..1000 {
            fake_wad(
                &wads.join(format!("decoy{i:04}.wad")),
                &[&format!("JUNK{i}A"), &format!("JUNK{i}B")],
            );
        }
        fake_wad(&wads.join("zz_walls.wad"), &["DUST0_WALL_03", "PARE59"]);
        fake_wad(&wads.join("zz_water.wad"), &["!LEANWATER_W5"]);

        let map = root.join("m.map");
        std::fs::write(
            &map,
            fake_map(
                "/Users/Otro/WADS/nada.wad",
                &["DUST0_WALL_03", "PARE59", "!LEANWATER_W5", "NULL"],
            ),
        )
        .unwrap();

        let mut opts = Options::default();
        opts.map_path = map.display().to_string();
        opts.tools_dir = tools.display().to_string();
        opts.wad_dir = wads.display().to_string();

        let (tx, _rx) = channel();
        let found = resolve_wads(&opts, &map, &tx);
        let mut names: Vec<String> = found.iter().map(|p| file_key(p)).collect();
        names.sort();
        assert_eq!(
            names,
            vec![
                "sdhlt.wad".to_string(),
                "zz_walls.wad".to_string(),
                "zz_water.wad".to_string(),
            ],
            "{names:?}"
        );

        std::fs::remove_dir_all(&root).ok();
    }

    /// A map whose own WADs all resolve should not drag the folder in at all,
    /// and no selection may ever exceed what CSG accepts.
    #[test]
    fn stays_under_the_csg_limit() {
        let root = std::env::temp_dir().join(format!("resdhlt_wadcap_{}", std::process::id()));
        let wads = root.join("wads");
        let tools = root.join("tools");
        std::fs::create_dir_all(&wads).unwrap();
        std::fs::create_dir_all(&tools).unwrap();
        fake_wad(&tools.join("sdhlt.wad"), &["NULL"]);

        // 300 WADs, each with its own texture, and a map that uses all of them.
        let mut used: Vec<String> = Vec::new();
        for i in 0..300 {
            let tex = format!("TEX{i:03}");
            fake_wad(&wads.join(format!("pack{i:03}.wad")), &[&tex]);
            used.push(tex);
        }

        let map = root.join("m.map");
        let good = wads.join("pack000.wad").display().to_string();
        std::fs::write(&map, fake_map(&good, &["TEX000", "NULL"])).unwrap();

        let mut opts = Options::default();
        opts.map_path = map.display().to_string();
        opts.tools_dir = tools.display().to_string();
        opts.wad_dir = wads.display().to_string();

        // Everything the map uses is already covered: no extras at all.
        let (tx, _rx) = channel();
        let found = resolve_wads(&opts, &map, &tx);
        assert_eq!(found.len(), 2, "{found:?}");

        // Now it needs one texture per WAD, far more than CSG can hold.
        let refs: Vec<&str> = used.iter().map(|s| s.as_str()).collect();
        std::fs::write(&map, fake_map("D:/nope/gone.wad", &refs)).unwrap();
        let (tx, _rx) = channel();
        let found = resolve_wads(&opts, &map, &tx);
        assert!(found.len() <= MAX_WADS, "{}", found.len());
        assert!(found.len() > 100, "{}", found.len());
        // 300 WADs, one texture each, all used: everything fits since the fork
        // raised MAX_WADPATHS.
        assert_eq!(found.len(), 301, "{}", found.len());

        std::fs::remove_dir_all(&root).ok();
    }
}
