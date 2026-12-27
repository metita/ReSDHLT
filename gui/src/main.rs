// Hide the console window on Windows release builds. Debug builds keep it so
// panics are visible.
#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

mod analysis;
#[macro_use]
mod i18n;
mod options;
mod projects;
mod runner;
mod studio;
mod theme;
mod update;
mod widgets;

use std::collections::HashMap;
use std::fs::{File, OpenOptions};
use std::path::{Path, PathBuf};
use std::time::Instant;

use eframe::egui;
use egui::{Align, Layout, RichText};
use fs2::FileExt;

use i18n::{n_, tr};
use options::{always_rules, AoMode, Options, Preset, VisMatrix, VisQuality, MAX_GUI_THREADS};
use projects::{FileEntry, FileKind, Library, Project};
use runner::{CompilePlan, Job, LineKind, Msg, RunOutcome, Stage, STAGES};
use theme::*;
use update::Release;
use widgets::*;

// ---------------------------------------------------------------- tabs

#[derive(PartialEq, Eq, Clone, Copy)]
enum Tab {
    Settings,
    Log,
    Projects,
    Compile,
    Csg,
    Bsp,
    Vis,
    Rad,
    Analysis,
    Advice,
}

impl Tab {
    fn label(self) -> &'static str {
        TABS.iter()
            .find(|(t, _)| *t == self)
            .map(|(_, l)| tr(l))
            .unwrap_or("")
    }
}

const TABS: [(Tab, &str); 10] = [
    (Tab::Settings, n_("Ajustes")),
    (Tab::Log, n_("Registro")),
    (Tab::Projects, n_("Proyectos")),
    (Tab::Compile, n_("Compilar")),
    (Tab::Csg, "CSG"),
    (Tab::Bsp, "BSP"),
    (Tab::Vis, "VIS"),
    (Tab::Rad, "RAD"),
    (Tab::Analysis, n_("Análisis")),
    (Tab::Advice, n_("Guía")),
];

// ---------------------------------------------------------------- app

struct StageState {
    secs: f64,
    ok: bool,
}

/// Cached filesystem checks. Doing them per frame would stat four files on
/// every repaint; they only change when the user edits a path.
#[derive(Default)]
struct Checks {
    map_key: String,
    map_ok: bool,
    tools_key: String,
    tools_ok: bool,
    plan_key: String,
    plan_errors: Vec<String>,
    checked_at: Option<Instant>,
    /// The tools folder in use is not the one shipped beside this executable,
    /// and the shipped one is newer. Updating the app does not touch a folder
    /// the user pointed somewhere else, so the compile would silently keep
    /// running the old binaries.
    tools_stale: Option<PathBuf>,
}

struct App {
    opts: Options,
    tab: Tab,
    job: Option<Job>,
    log: Vec<(LineKind, String)>,
    running_stage: Option<Stage>,
    stage_since: Option<Instant>,
    run_since: Option<Instant>,
    done: HashMap<&'static str, StageState>,
    total_secs: Option<f64>,
    last_outcome: Option<RunOutcome>,
    status: String,
    checks: Checks,
    log_filter: String,
    only_problems: bool,
    show_command: bool,
    applied_scale: f32,

    // ---- projects ----
    lib: Library,
    active: Option<usize>,
    selected: Option<usize>,
    new_name: String,
    rename_buf: Option<(usize, String)>,
    confirm_delete: Option<usize>,
    confirm_clean: bool,
    /// The project file is written a moment after the last edit rather than on
    /// every keystroke, so dragging a slider is not a burst of disk writes.
    dirty_since: Option<Instant>,
    project_filter: String,
    files: Vec<FileEntry>,
    files_dir: Option<PathBuf>,
    files_at: Option<Instant>,
    /// Selected row in the folder view, and the two in-place edits it offers.
    file_sel: Option<PathBuf>,
    file_rename: Option<(PathBuf, String)>,
    file_delete: Option<PathBuf>,

    // ---- updates ----
    update_check: Option<update::Check>,
    update_found: Option<Release>,
    update_status: String,
    update_window: bool,
    /// The launch check has already gone out. Until it does, the daily throttle
    /// is ignored: updating on startup is pointless if yesterday's check still
    /// counts.
    startup_check_done: bool,
    update_install: Option<update::Install>,
    installing: bool,

    // ---- analysis ----
    analysis_job: Option<analysis::Job>,
    analysis_report: Option<analysis::Report>,
    analysis_status: String,
    /// .bsp picked by hand. Empty means the last compile's result.
    analysis_bsp: String,

    // ---- game ----
    /// What the last copy or launch did, shown next to its buttons.
    game_status: String,
    /// A compile just ended; ask for attention on the next frame.
    want_attention: bool,
}

impl Default for App {
    fn default() -> Self {
        // The system's language until the saved preference is read, so even
        // an error loading it is shown in a language the user reads.
        i18n::set("");
        let mut startup_errors = Vec::new();
        let mut opts = match load_profile() {
            Ok(Some(opts)) => opts,
            Ok(None) => Options::first_launch(),
            Err(error) => {
                startup_errors.push(error);
                Options::first_launch()
            }
        };
        if opts.tools_dir.trim().is_empty() {
            if let Some(d) = detect_tools_dir() {
                opts.tools_dir = d;
            }
        }
        if !(0.7..=2.0).contains(&opts.ui_scale) {
            opts.ui_scale = 1.0;
        }

        // Come back to whatever project was open, with its options, so the
        // window opens ready to compile.
        let lib = match load_library() {
            Ok(lib) => lib,
            Err(error) => {
                startup_errors.push(error);
                Library::default()
            }
        };
        i18n::set(&lib.lang);
        let active = lib.active.as_deref().and_then(|name| lib.index_of(name));
        if let Some(i) = active {
            opts = lib.projects[i].opts.clone();
            if opts.tools_dir.trim().is_empty() {
                if let Some(d) = detect_tools_dir() {
                    opts.tools_dir = d;
                }
            }
        }
        let status = if startup_errors.is_empty() {
            match active {
                Some(i) => tf!("Proyecto '{name}' cargado.", name = lib.projects[i].name),
                None if !opts.tools_dir.is_empty() => tr("Elige un mapa para empezar.").to_string(),
                None => tr("Elige un .map y la carpeta de herramientas.").to_string(),
            }
        } else {
            startup_errors.join(" | ")
        };

        Self::from_state(opts, lib, active, status)
    }
}

impl App {
    fn from_state(opts: Options, lib: Library, active: Option<usize>, status: String) -> Self {
        Self {
            opts,
            tab: Tab::Compile,
            job: None,
            log: Vec::new(),
            running_stage: None,
            stage_since: None,
            run_since: None,
            done: HashMap::new(),
            total_secs: None,
            last_outcome: None,
            status,
            checks: Checks::default(),
            log_filter: String::new(),
            only_problems: false,
            show_command: false,
            applied_scale: 0.0,

            selected: active,
            lib,
            active,
            new_name: String::new(),
            rename_buf: None,
            confirm_delete: None,
            confirm_clean: false,
            dirty_since: None,
            project_filter: String::new(),
            files: Vec::new(),
            files_dir: None,
            files_at: None,
            file_sel: None,
            file_rename: None,
            file_delete: None,

            update_check: None,
            update_found: None,
            update_status: String::new(),
            update_window: false,
            startup_check_done: false,
            update_install: None,
            installing: false,

            analysis_job: None,
            analysis_report: None,
            analysis_status: String::new(),
            analysis_bsp: String::new(),
            game_status: String::new(),
            want_attention: false,
        }
    }
}

// ---------------------------------------------------------------- profile

fn legacy_state_path(name: &str) -> Option<PathBuf> {
    std::env::current_exe()
        .ok()
        .and_then(|path| path.parent().map(|dir| dir.join(name)))
}

fn state_path(name: &str) -> Option<PathBuf> {
    std::env::var_os("LOCALAPPDATA")
        .map(PathBuf::from)
        .map(|dir| dir.join("ReSDHLT").join(name))
        .or_else(|| legacy_state_path(name))
}

fn migrate_legacy_state(name: &str, destination: &Path) -> Result<(), String> {
    if destination.exists() {
        return Ok(());
    }
    let Some(legacy) = legacy_state_path(name) else {
        return Ok(());
    };
    if legacy == destination || !legacy.is_file() {
        return Ok(());
    }
    let text = std::fs::read_to_string(&legacy).map_err(|error| {
        tf!(
            "no pude migrar {path}: {error}",
            path = legacy.display(),
            error
        )
    })?;
    projects::atomic_write(destination, &text).map_err(|error| {
        tf!(
            "no pude migrar a {path}: {error}",
            path = destination.display(),
            error
        )
    })
}

fn profile_path() -> Option<PathBuf> {
    state_path("resdhlt-gui.json")
}

fn load_profile() -> Result<Option<Options>, String> {
    let path = profile_path().ok_or(tr("no pude determinar dónde leer las preferencias"))?;
    migrate_legacy_state("resdhlt-gui.json", &path)?;
    match std::fs::read_to_string(&path) {
        Ok(text) => serde_json::from_str::<Options>(&text)
            .map(|mut opts| {
                opts.migrate_defaults();
                Some(opts)
            })
            .map_err(|error| {
                tf!(
                    "{path} está corrupto: {error}",
                    path = path.display(),
                    error
                )
            }),
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(error) => Err(tf!(
            "no pude leer {path}: {error}",
            path = path.display(),
            error
        )),
    }
}

fn library_path() -> Option<PathBuf> {
    state_path("resdhlt-projects.json")
}

struct AppInstanceLock {
    file: File,
}

impl Drop for AppInstanceLock {
    fn drop(&mut self) {
        let _ = FileExt::unlock(&self.file);
    }
}

fn acquire_app_instance_lock(path: &Path) -> Result<AppInstanceLock, String> {
    let parent = path.parent().ok_or(tr("ruta de lock sin carpeta"))?;
    std::fs::create_dir_all(parent).map_err(|error| error.to_string())?;
    let file = OpenOptions::new()
        .create(true)
        .truncate(false)
        .read(true)
        .write(true)
        .open(path)
        .map_err(|error| {
            tf!(
                "no pude abrir {path}: {error}",
                path = path.display(),
                error
            )
        })?;
    file.try_lock_exclusive().map_err(|_| {
        tr("ReSDHLT ya está abierto. Usa la ventana existente para evitar perder proyectos.")
            .to_string()
    })?;
    Ok(AppInstanceLock { file })
}

fn load_library() -> Result<Library, String> {
    let path = library_path().ok_or(tr("no pude determinar dónde leer los proyectos"))?;
    migrate_legacy_state("resdhlt-projects.json", &path)?;
    Library::load_checked(&path)
}

fn save_profile(opts: &Options) -> Result<(), String> {
    let path = profile_path().ok_or(tr("no pude determinar dónde guardar"))?;
    let text = serde_json::to_string_pretty(opts).map_err(|e| e.to_string())?;
    projects::atomic_write(&path, &text)
}

// ---------------------------------------------------------------- helpers

fn has_tools(dir: &Path) -> bool {
    dir.join("sdHLCSG.exe").is_file() || dir.join("sdHLCSG").is_file()
}

fn dir_has_wads(dir: &Path) -> bool {
    std::fs::read_dir(dir)
        .map(|entries| {
            entries.flatten().any(|e| {
                e.path()
                    .extension()
                    .and_then(|x| x.to_str())
                    .map(|x| x.eq_ignore_ascii_case("wad"))
                    .unwrap_or(false)
            })
        })
        .unwrap_or(false)
}

/// Looks for the tools next to the GUI, which is where they end up in a normal
/// build of this repository. Saves the first-run user from browsing.
/// The `tools` folder that ships beside this executable, which is the one the
/// updater replaces.
fn bundled_tools_dir() -> Option<PathBuf> {
    let exe = std::env::current_exe().ok()?;
    let dir = exe.parent()?;
    [dir.join("tools"), dir.to_path_buf()]
        .into_iter()
        .find(|d| has_tools(d))
}

/// Compares the tools folder in use against the one shipped with the app and
/// returns the shipped one when it is newer.
///
/// The updater swaps the app and the `tools` beside it, but somebody who
/// pointed this at their editor's own copy (JACK, Hammer, an old install) keeps
/// compiling with those binaries after every update, with no sign that the new
/// options are missing until a compile dies on "Unknown option".
fn stale_against_bundled(in_use: &Path) -> Option<PathBuf> {
    let bundled = bundled_tools_dir()?;
    let same = std::fs::canonicalize(&bundled).ok()? == std::fs::canonicalize(in_use).ok()?;
    if same {
        return None;
    }

    let built = |dir: &Path| {
        std::fs::metadata(dir.join("sdHLCSG.exe"))
            .or_else(|_| std::fs::metadata(dir.join("sdHLCSG")))
            .and_then(|md| md.modified())
            .ok()
    };
    (built(&bundled)? > built(in_use)?).then_some(bundled)
}

/// Copies the shipped tools over the folder in use, for the mapper whose editor
/// launches the compilers from its own folder and needs them current there.
fn copy_bundled_tools(from: &Path, to: &Path) -> Result<usize, String> {
    let mut copied = 0;
    for entry in std::fs::read_dir(from).map_err(|e| e.to_string())? {
        let entry = entry.map_err(|e| e.to_string())?;
        if !entry.file_type().map(|t| t.is_file()).unwrap_or(false) {
            continue;
        }
        std::fs::copy(entry.path(), to.join(entry.file_name())).map_err(|e| {
            tf!(
                "no pude copiar {file}: {e}",
                file = entry.file_name().to_string_lossy(),
                e
            )
        })?;
        copied += 1;
    }
    Ok(copied)
}

fn detect_tools_dir() -> Option<String> {
    let mut roots: Vec<PathBuf> = Vec::new();
    if let Ok(exe) = std::env::current_exe() {
        if let Some(d) = exe.parent() {
            roots.push(d.to_path_buf());
            roots.push(d.join("tools"));
            if let Some(up) = d.parent() {
                roots.push(up.join("tools"));
            }
        }
    }
    if let Ok(cwd) = std::env::current_dir() {
        roots.push(cwd.join("tools"));
        roots.push(cwd);
    }
    roots
        .into_iter()
        .find(|d| has_tools(d))
        .map(|d| d.display().to_string())
}

fn pick_file(filter_name: &str, ext: &str) -> Option<String> {
    rfd::FileDialog::new()
        .add_filter(filter_name, &[ext])
        .pick_file()
        .map(|p| p.display().to_string())
}

fn pick_dir() -> Option<String> {
    rfd::FileDialog::new()
        .pick_folder()
        .map(|p| p.display().to_string())
}

/// Opens the containing folder with the file highlighted, which is what people
/// mean by "show me where this is".
fn reveal_in_explorer(path: &Path) {
    #[cfg(windows)]
    {
        let _ = std::process::Command::new("explorer")
            .arg(format!("/select,{}", path.display()))
            .spawn();
    }
    #[cfg(not(windows))]
    {
        if let Some(dir) = path.parent() {
            open_in_explorer(dir);
        }
    }
}

fn open_in_explorer(path: &Path) {
    #[cfg(windows)]
    let _ = std::process::Command::new("explorer").arg(path).spawn();
    #[cfg(target_os = "macos")]
    let _ = std::process::Command::new("open").arg(path).spawn();
    #[cfg(all(unix, not(target_os = "macos")))]
    let _ = std::process::Command::new("xdg-open").arg(path).spawn();
}

/// Whether two paths point at the same file on disk, so the delete prompt can
/// warn when it is about to remove the project's own source map.
fn same_file(a: &Path, b: &Path) -> bool {
    if a.as_os_str().is_empty() || b.as_os_str().is_empty() {
        return false;
    }
    match (std::fs::canonicalize(a), std::fs::canonicalize(b)) {
        (Ok(x), Ok(y)) => x == y,
        _ => a == b,
    }
}

fn fmt_unix_age(secs: u64) -> String {
    let now = projects::now_secs();
    if secs == 0 || secs > now {
        return String::new();
    }
    projects::fmt_age(std::time::UNIX_EPOCH + std::time::Duration::from_secs(secs))
}

fn fmt_secs(s: f64) -> String {
    if s >= 60.0 {
        format!("{}m {:02.0}s", (s / 60.0).floor(), s % 60.0)
    } else {
        format!("{s:.1}s")
    }
}

// ---------------------------------------------------------------- impl

impl App {
    fn drain_messages(&mut self) {
        let mut finished = false;
        if let Some(job) = &self.job {
            while let Ok(msg) = job.rx.try_recv() {
                match msg {
                    Msg::Line(kind, text) => {
                        self.log.push((kind, text));
                        // Keep the log bounded; RAD can emit a lot.
                        if self.log.len() > 6000 {
                            self.log.drain(0..2000);
                        }
                    }
                    Msg::StageStart(s) => {
                        self.running_stage = Some(s);
                        self.stage_since = Some(Instant::now());
                        self.status = tf!("{stage} en curso...", stage = s.name());
                    }
                    Msg::StageDone(s, secs, ok) => {
                        self.done.insert(s.name(), StageState { secs, ok });
                        self.running_stage = None;
                        self.stage_since = None;
                    }
                    Msg::Finished(total, outcome) => {
                        self.total_secs = Some(total);
                        self.last_outcome = Some(outcome);
                        self.running_stage = None;
                        self.stage_since = None;
                        self.run_since = None;
                        self.status = match outcome {
                            RunOutcome::Succeeded => tf!("Listo en {time}", time = fmt_secs(total)),
                            RunOutcome::Failed => tr("Terminó con errores").to_string(),
                            RunOutcome::Cancelled => {
                                tf!("Cancelado después de {time}", time = fmt_secs(total))
                            }
                        };
                        finished = true;
                    }
                }
            }
        }
        if finished {
            self.job = None;
            self.want_attention = self.lib.game.notify;
            if self.last_outcome == Some(RunOutcome::Succeeded)
                && !self.opts.leakonly
                && (self.lib.game.copy || self.lib.game.launch)
            {
                self.deliver_to_game(self.lib.game.launch);
            }
            if self.last_outcome == Some(RunOutcome::Succeeded)
                && self.lib.analysis.after_compile
                && self.opts.run_bsp | self.opts.run_vis | self.opts.run_rad
            {
                self.analysis_bsp.clear();
                self.start_analysis();
            }
        }
    }

    // ---------------- game ----------------

    /// Copies the last compiled .bsp into the game's maps folder and, when
    /// asked, starts the game on it. Says what happened in the log too, so an
    /// automatic copy after a compile is not silent.
    fn deliver_to_game(&mut self, launch: bool) {
        let game = self.lib.game.clone();
        let result = (|| -> Result<String, String> {
            let bsp = self
                .compiled_bsp()
                .ok_or(tr("No hay un .bsp compilado que copiar."))?;
            let maps = game.maps_dir().ok_or(tr("Indica la carpeta del juego."))?;
            if !maps.is_dir() {
                return Err(tf!("No existe {path}.", path = maps.display()));
            }
            let file = bsp.file_name().ok_or(tr("El .bsp no tiene nombre."))?;
            let dst = maps.join(file);
            std::fs::copy(&bsp, &dst).map_err(|e| {
                tf!(
                    "No pude copiar a {path}: {e}. Si el juego tiene ese mapa abierto, ciérralo.",
                    path = dst.display(),
                    e
                )
            })?;
            let mut done = tf!("Copiado a {path}", path = dst.display());
            if launch {
                let exe = game.executable().ok_or(tf!(
                    "{done}, pero no encontré hl.exe ni cstrike.exe en {path}.",
                    done,
                    path = game.dir.trim()
                ))?;
                let name = bsp
                    .file_stem()
                    .and_then(|s| s.to_str())
                    .ok_or(tr("El nombre del mapa no es texto válido."))?;
                std::process::Command::new(&exe)
                    .current_dir(game.dir.trim())
                    .args(game.launch_args(name))
                    .spawn()
                    .map_err(|e| {
                        tf!(
                            "{done}, pero no pude abrir {path}: {e}",
                            done,
                            path = exe.display(),
                            e
                        )
                    })?;
                return Ok(tf!("{done} y juego abierto en el mapa.", done));
            }
            done.push('.');
            Ok(done)
        })();
        match result {
            Ok(text) => {
                self.log.push((LineKind::Success, text.clone()));
                self.game_status = text;
            }
            Err(text) => {
                self.log.push((LineKind::Warning, text.clone()));
                self.game_status = text;
            }
        }
    }

    fn ui_game_card(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        let before = self.lib.game.clone();
        card(
            ui,
            tr("Probar en el juego"),
            tr("qué hacer con el mapa cuando termina de compilar"),
            |ui| {
                row(
                    ui,
                    m,
                    tr("Carpeta del juego"),
                    tr(
                        "La carpeta donde está hl.exe o cstrike.exe, por ejemplo la de \
                     Half-Life en Steam. El mapa se copia a la subcarpeta cstrike/maps de \
                     esa carpeta, y RAD lee de ahí los .mdl para las sombras de los \
                     modelos. Vale para todos los proyectos.",
                    ),
                    None,
                    |ui| {
                        let ok = (!self.lib.game.dir.trim().is_empty())
                            .then(|| self.lib.game.maps_dir().is_some_and(|p| p.is_dir()));
                        path_row(
                            ui,
                            m,
                            &mut self.lib.game.dir,
                            ok,
                            tr("Buscar"),
                            pick_dir,
                            true,
                        );
                    },
                );
                toggle_row(
                    ui,
                    m,
                    tr("Copiar el mapa al juego"),
                    tr(
                        "Cada vez que una compilación termina bien, copia el .bsp a la carpeta \
                     maps del juego. Si el juego tiene ese mapa abierto, Windows no deja \
                     reemplazarlo: cambia de mapa o cierra el juego antes.",
                    ),
                    None,
                    &mut self.lib.game.copy,
                );
                toggle_row(
                    ui,
                    m,
                    tr("Abrir el juego al terminar"),
                    tr(
                        "Cada vez que una compilación termina bien, copia el .bsp y abre el juego \
                     directamente en el mapa. No aplica cuando solo se buscan leaks.",
                    ),
                    None,
                    &mut self.lib.game.launch,
                );
                row(
                    ui,
                    m,
                    tr("Parámetros del juego"),
                    tr(
                        "Parámetros extra para abrir el juego, separados por espacios. La GUI ya \
                     agrega -game cstrike y +map con el nombre del mapa.",
                    ),
                    Some(tr("opcional")),
                    |ui| {
                        ui.add(
                            egui::TextEdit::singleline(&mut self.lib.game.args)
                                .desired_width((ui.available_width() - 8.0).max(120.0))
                                .hint_text("-console -windowed -w 1280"),
                        );
                    },
                );
                toggle_row(
                    ui,
                    m,
                    tr("Avisar al terminar"),
                    tr(
                        "Cuando una compilación termina y esta ventana no está al frente, su \
                     botón en la barra de tareas parpadea.",
                    ),
                    Some(tr("recomendado")),
                    &mut self.lib.game.notify,
                );

                let ready = self.job.is_none()
                    && self.compiled_bsp().is_some()
                    && self.lib.game.maps_dir().is_some_and(|p| p.is_dir());
                ui.add_space(6.0);
                ui.horizontal(|ui| {
                    if ui
                        .add_enabled(
                            ready,
                            egui::Button::new(RichText::new(tr("Probar ahora")).strong()),
                        )
                        .on_hover_text(tr(
                            "Copia el último .bsp compilado y abre el juego en ese mapa",
                        ))
                        .clicked()
                    {
                        self.deliver_to_game(true);
                    }
                    if ui
                        .add_enabled(ready, egui::Button::new(tr("Solo copiar")))
                        .on_hover_text(tr(
                            "Copia el último .bsp compilado a la carpeta maps del juego",
                        ))
                        .clicked()
                    {
                        self.deliver_to_game(false);
                    }
                    ui.label(RichText::new(&self.game_status).color(MUTED).small());
                });
            },
        );
        // Global like the analysis switches; persist right away.
        if self.lib.game != before {
            self.save_library();
        }
    }

    // ---------------- analysis ----------------

    /// The .bsp the last compile left: beside the project folder when the
    /// output is organised, in the scratch folder, or next to the source map.
    fn compiled_bsp(&self) -> Option<PathBuf> {
        let map = Path::new(self.opts.map_path.trim());
        let name = map.file_stem()?.to_os_string();
        let mut file = PathBuf::from(name);
        file.set_extension("bsp");
        [
            self.opts.output_base(),
            self.opts.work_dir(),
            map.parent().map(|p| p.to_path_buf()),
        ]
        .into_iter()
        .flatten()
        .map(|dir| dir.join(&file))
        .find(|p| p.is_file())
    }

    fn analysis_target(&self) -> Option<PathBuf> {
        let manual = self.analysis_bsp.trim();
        if manual.is_empty() {
            self.compiled_bsp()
        } else {
            Some(PathBuf::from(manual))
        }
    }

    fn start_analysis(&mut self) {
        if self.analysis_job.is_some() {
            return;
        }
        let Some(bsp) = self.analysis_target().filter(|p| p.is_file()) else {
            self.analysis_status =
                tr("No hay .bsp para analizar: compila el mapa o elige uno.").into();
            return;
        };
        // The source map only helps if it is the one this .bsp came from.
        let map = PathBuf::from(self.opts.map_path.trim());
        let map = (map.file_stem() == bsp.file_stem() && map.is_file()).then_some(map);
        self.analysis_status = tf!("Analizando {path}", path = bsp.display());
        self.analysis_job = Some(analysis::start(bsp, map, self.lib.analysis.clone()));
    }

    fn drain_analysis(&mut self) {
        let Some(job) = &self.analysis_job else {
            return;
        };
        let mut done = false;
        while let Ok(msg) = job.rx.try_recv() {
            match msg {
                analysis::Msg::Progress(text) => self.analysis_status = text,
                analysis::Msg::Done(Ok(report)) => {
                    let problems = report
                        .sections
                        .iter()
                        .filter(|s| {
                            matches!(s.level, analysis::Level::Warn | analysis::Level::Error)
                        })
                        .count();
                    self.analysis_status = tf!(
                        "Análisis listo en {time}: {result}",
                        time = fmt_secs(report.secs),
                        result = if problems == 0 {
                            tr("sin problemas").to_string()
                        } else {
                            tf!("{problems} apartados para revisar", problems)
                        }
                    );
                    self.analysis_report = Some(report);
                    done = true;
                }
                analysis::Msg::Done(Err(error)) => {
                    self.analysis_status = error;
                    done = true;
                }
            }
        }
        if done {
            self.analysis_job = None;
        }
    }

    // ---------------- updates ----------------

    /// Once on launch, and once a day after that while the app stays open.
    ///
    /// The launch check ignores the daily throttle, but installation always
    /// requires an explicit click in the release window.
    fn maybe_check_updates(&mut self) {
        const DAY: u64 = 24 * 60 * 60;
        if !self.lib.check_updates || self.update_check.is_some() || self.update_found.is_some() {
            return;
        }
        if !self.startup_check_done {
            self.startup_check_done = true;
            self.start_update_check(false);
            return;
        }
        if projects::now_secs().saturating_sub(self.lib.last_update_check) < DAY {
            return;
        }
        self.start_update_check(false);
    }

    fn start_update_check(&mut self, manual: bool) {
        if self.update_check.is_some() {
            return;
        }
        self.lib.last_update_check = projects::now_secs();
        self.save_library();
        self.update_status = tr("Buscando actualizaciones...").to_string();
        if manual {
            self.status = self.update_status.clone();
        }
        self.update_check = Some(update::check());
    }

    fn drain_update_check(&mut self) {
        let Some(check) = &self.update_check else {
            return;
        };
        let Ok(msg) = check.rx.try_recv() else {
            return;
        };
        self.update_check = None;
        match msg {
            update::Msg::Available(release) => {
                self.update_status = tf!("Hay una versión nueva: {tag}", tag = release.tag);
                self.status = self.update_status.clone();
                self.update_window = true;
                self.update_found = Some(release);
            }
            update::Msg::UpToDate => {
                self.update_status = tf!(
                    "Estás en la última versión ({version}).",
                    version = update::Version::current()
                );
            }
            update::Msg::Failed(e) => {
                self.update_status = tf!("No pude comprobar actualizaciones: {e}", e);
            }
        }
    }

    /// The confirmation window: what is going to be installed, and from where.
    fn ui_update_window(&mut self, ctx: &egui::Context) {
        if !self.update_window {
            return;
        }
        let Some(release) = self.update_found.clone() else {
            self.update_window = false;
            return;
        };

        let mut open = true;
        let mut install = false;
        egui::Window::new(tr("Actualización disponible"))
            .open(&mut open)
            .collapsible(false)
            .resizable(true)
            .default_width(560.0)
            .anchor(egui::Align2::CENTER_CENTER, egui::vec2(0.0, 0.0))
            .show(ctx, |ui| {
                ui.horizontal(|ui| {
                    ui.label(
                        RichText::new(format!(
                            "{} -> {}",
                            update::Version::current(),
                            release.version
                        ))
                        .color(TEXT)
                        .strong()
                        .size(15.0),
                    );
                    chip(ui, &release.tag, ACCENT);
                });
                ui.add_space(6.0);
                ui.label(
                    RichText::new(format!(
                        "{} · {} · github.com/{}",
                        release.asset_name,
                        projects::fmt_size(release.asset_size),
                        update::REPO
                    ))
                    .color(MUTED)
                    .small(),
                );
                ui.add_space(10.0);

                if !release.notes.trim().is_empty() {
                    egui::ScrollArea::vertical()
                        .id_source("release_notes")
                        .max_height(260.0)
                        .show(ui, |ui| {
                            ui.label(RichText::new(release.notes.trim()).color(TEXT).small());
                        });
                    ui.add_space(10.0);
                }

                ui.label(
                    RichText::new(tr(
                        "Se descarga el .zip de la release, se reemplazan el ejecutable y \
                         la carpeta tools, y la GUI se reinicia sola. Tus proyectos y \
                         preferencias no se tocan.",
                    ))
                    .color(MUTED)
                    .small(),
                );
                ui.add_space(10.0);

                ui.horizontal(|ui| {
                    let btn = egui::Button::new(
                        RichText::new(if self.installing {
                            tr("Instalando...")
                        } else {
                            tr("Actualizar ahora")
                        })
                        .strong(),
                    )
                    .min_size(egui::vec2(170.0, 30.0))
                    .fill(ACCENT_DEEP)
                    .stroke(egui::Stroke::new(1.0_f32, ACCENT));
                    if ui
                        .add_enabled(!self.installing && self.job.is_none(), btn)
                        .on_hover_text(if self.job.is_some() {
                            tr("Cancela o espera la compilación antes de actualizar.")
                        } else {
                            tr("Descargar e instalar esta versión.")
                        })
                        .clicked()
                    {
                        install = true;
                    }
                    if ui.button(tr("Ahora no")).clicked() {
                        self.update_window = false;
                    }
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        ui.hyperlink_to(
                            tr("Ver en GitHub"),
                            format!("https://github.com/{}/releases/latest", update::REPO),
                        );
                    });
                });

                if !self.update_status.is_empty() {
                    ui.add_space(6.0);
                    ui.label(RichText::new(&self.update_status).color(MUTED).small());
                }
            });

        if !open {
            self.update_window = false;
        }
        if install {
            self.do_install(&release);
        }
    }

    /// Downloads and stages in a worker. `drain_install` closes the app only
    /// after the swap helper is ready.
    fn do_install(&mut self, release: &Release) {
        if self.job.is_some() || self.installing {
            self.update_status =
                tr("Cancela o espera la compilación antes de actualizar.").to_string();
            return;
        }
        self.installing = true;
        self.update_status = tr("Descargando...").to_string();
        self.update_install = Some(update::install_async(release.clone()));
    }

    fn drain_install(&mut self, ctx: &egui::Context) {
        let Some(install) = &self.update_install else {
            return;
        };
        let Ok(result) = install.rx.try_recv() else {
            return;
        };
        self.update_install = None;
        match result {
            Ok(()) => {
                // The helper is waiting for this process to exit before it
                // can replace the files.
                let _ = save_profile(&self.opts);
                self.sync_active_project();
                self.save_library();
                ctx.send_viewport_cmd(egui::ViewportCommand::Close);
            }
            Err(e) => {
                self.installing = false;
                self.update_status = tf!("Falló la actualización: {e}", e);
                self.status = self.update_status.clone();
                // Leave the window up with the button in it rather than a dead
                // status line, so a failed automatic update can be retried.
                self.update_window = true;
            }
        }
    }

    // ---------------- projects ----------------

    fn save_library(&mut self) {
        self.lib.active = self.active.map(|i| self.lib.projects[i].name.clone());
        if let Some(path) = library_path() {
            if let Err(e) = self.lib.save(&path) {
                self.status = tf!("No pude guardar los proyectos: {e}", e);
                return;
            }
        }
        self.dirty_since = None;
    }

    /// Keeps the open project in step with whatever the user is editing, then
    /// writes it out once the edits stop. Comparing the whole options struct is
    /// simpler than tracking every widget, and cheap at this size.
    fn sync_active_project(&mut self) {
        if let Some(i) = self.active {
            if self.lib.projects[i].opts != self.opts {
                self.lib.projects[i].opts = self.opts.clone();
                self.lib.projects[i].last_used = projects::now_secs();
                self.dirty_since = Some(Instant::now());
            }
        }
        // A short delay so dragging a slider is one write, not hundreds.
        if let Some(since) = self.dirty_since {
            if since.elapsed().as_millis() > 800 {
                self.save_library();
            }
        }
    }

    fn load_project(&mut self, index: usize) {
        // Whatever is on screen belongs to the project being left.
        self.sync_active_project();
        if self.dirty_since.is_some() {
            self.save_library();
        }

        let project = &mut self.lib.projects[index];
        project.last_used = projects::now_secs();
        project.opts.project_name = project.name.clone();
        self.opts = project.opts.clone();
        // A project saved on another machine may point at tools that are not
        // there any more; the local ones are the ones that work.
        if !has_tools(Path::new(self.opts.tools_dir.trim())) {
            if let Some(d) = detect_tools_dir() {
                self.opts.tools_dir = d;
            }
        }
        self.active = Some(index);
        self.selected = Some(index);
        self.status = tf!(
            "Proyecto '{name}' cargado.",
            name = self.lib.projects[index].name
        );
        self.files_at = None; // force a folder rescan
        self.save_library();
        let _ = save_profile(&self.opts);
    }

    fn create_project(&mut self, name: &str, opts: Options) {
        let name = self.lib.unique_name(name);
        let mut opts = opts;
        opts.project_name = name.clone();
        self.opts.project_name = name.clone();
        self.lib.projects.push(Project::new(&name, opts));
        self.lib.sort_by_name();
        let index = self.lib.index_of(&name).unwrap_or(0);
        self.active = Some(index);
        self.selected = Some(index);
        self.status = tf!("Proyecto '{name}' creado.", name);
        self.new_name.clear();
        self.files_at = None;
        self.save_library();
    }

    fn delete_project(&mut self, index: usize) {
        let name = self.lib.projects.remove(index).name;
        // Indices shift; whatever was pointing past the hole moves with it.
        let fix = |cur: Option<usize>| match cur {
            Some(i) if i == index => None,
            Some(i) if i > index => Some(i - 1),
            other => other,
        };
        self.active = fix(self.active);
        self.selected = fix(self.selected);
        self.confirm_delete = None;
        self.status = tf!(
            "Proyecto '{name}' borrado. Los archivos del mapa no se tocaron.",
            name
        );
        self.save_library();
    }

    /// Files in the open project's folder, rescanned when stale.
    fn refresh_files(&mut self, force: bool) {
        let dir = self
            .selected
            .and_then(|i| self.lib.projects[i].folder())
            .or_else(|| {
                Path::new(self.opts.output_dir.trim())
                    .is_dir()
                    .then(|| PathBuf::from(self.opts.output_dir.trim()))
            })
            .or_else(|| {
                Path::new(self.opts.map_path.trim())
                    .parent()
                    .filter(|p| p.is_dir())
                    .map(|p| p.to_path_buf())
            });

        let stale = self
            .files_at
            .map(|t| t.elapsed().as_secs() >= 3)
            .unwrap_or(true);
        if !force && !stale && dir == self.files_dir {
            return;
        }
        self.files = dir
            .as_deref()
            .map(projects::scan_folder)
            .unwrap_or_default();

        self.files_dir = dir;
        self.files_at = Some(Instant::now());
    }

    fn refresh_checks(&mut self) {
        let periodic = self
            .checks
            .checked_at
            .map(|at| at.elapsed().as_secs() >= 2)
            .unwrap_or(true);
        let tools_key = format!(
            "{}|{}{}{}{}",
            self.opts.tools_dir,
            self.opts.run_csg as u8,
            self.opts.run_bsp as u8,
            self.opts.run_vis as u8,
            self.opts.run_rad as u8
        );
        let plan_key = format!(
            "{}|{}|{}|{}|{}|{}{}{}{}|{}|{}|{}|{}",
            self.opts.map_path,
            self.opts.tools_dir,
            self.opts.output_dir,
            self.opts.project_name,
            self.opts.organize_output as u8,
            self.opts.run_csg as u8,
            self.opts.run_bsp as u8,
            self.opts.run_vis as u8,
            self.opts.run_rad as u8,
            self.opts.csg_extra,
            self.opts.bsp_extra,
            self.opts.vis_extra,
            self.opts.rad_extra
        );
        if self.checks.map_key != self.opts.map_path && self.job.is_none() {
            self.last_outcome = None;
            self.total_secs = None;
            self.done.clear();
        }
        if periodic || self.checks.map_key != self.opts.map_path {
            self.checks.map_key = self.opts.map_path.clone();
            self.checks.map_ok = !self.opts.map_path.trim().is_empty()
                && Path::new(self.opts.map_path.trim()).is_file();
        }
        if periodic || self.checks.tools_key != tools_key {
            self.checks.tools_key = tools_key;
            let dir = Path::new(self.opts.tools_dir.trim());
            self.checks.tools_ok = !self.opts.tools_dir.trim().is_empty()
                && STAGES.iter().all(|stage| {
                    let enabled = match stage {
                        Stage::Csg => self.opts.run_csg,
                        Stage::Bsp => self.opts.run_bsp,
                        Stage::Vis => self.opts.run_vis,
                        Stage::Rad => self.opts.run_rad,
                    };
                    !enabled
                        || dir.join(format!("{}.exe", stage.exe())).is_file()
                        || dir.join(stage.exe()).is_file()
                });
            self.checks.tools_stale = self
                .checks
                .tools_ok
                .then(|| stale_against_bundled(Path::new(self.opts.tools_dir.trim())))
                .flatten();
        }
        if periodic || self.checks.plan_key != plan_key {
            self.checks.plan_key = plan_key;
            self.checks.plan_errors = runner::validation_errors(&self.opts);
        }
        if periodic {
            self.checks.checked_at = Some(Instant::now());
        }
    }

    fn can_run(&self) -> bool {
        self.job.is_none() && !self.installing && self.checks.plan_errors.is_empty()
    }

    fn enabled_stages(&self) -> usize {
        [
            self.opts.run_csg,
            self.opts.run_bsp,
            self.opts.run_vis,
            self.opts.run_rad,
        ]
        .iter()
        .filter(|b| **b)
        .count()
    }

    /// Where the .bsp ends up: the project's folder inside the output folder if
    /// there is one, else next to the source map.
    fn result_dir(&self) -> Option<PathBuf> {
        if let Some(base) = self.opts.output_base() {
            if base.is_dir() {
                return Some(base);
            }
        }
        if self.opts.uses_output_dir() {
            let p = PathBuf::from(self.opts.output_dir.trim());
            return p.is_dir().then_some(p);
        }
        Path::new(self.opts.map_path.trim())
            .parent()
            .map(|p| p.to_path_buf())
            .filter(|p| p.is_dir())
    }

    fn start(&mut self) {
        self.opts.normalize_paths();
        let plan = match CompilePlan::new(self.opts.clone(), self.lib.game.mod_dir()) {
            Ok(plan) => plan,
            Err(errors) => {
                self.status = errors
                    .first()
                    .cloned()
                    .unwrap_or_else(|| tr("No se puede iniciar la compilación.").to_string());
                self.log
                    .extend(errors.into_iter().map(|error| (LineKind::Error, error)));
                self.last_outcome = Some(RunOutcome::Failed);
                return;
            }
        };
        // Persist before every run, so a crash mid-compile cannot lose settings.
        let _ = save_profile(&self.opts);
        self.log.clear();
        self.done.clear();
        self.total_secs = None;
        self.last_outcome = None;
        self.run_since = Some(Instant::now());
        self.job = Some(runner::start(plan));
        // The project should hold what was actually compiled, even if the
        // window never gets closed cleanly afterwards.
        self.sync_active_project();
        self.save_library();
        self.files_at = None;
    }

    fn handle_drops(&mut self, ctx: &egui::Context) {
        let dropped: Vec<PathBuf> = ctx.input(|i| {
            i.raw
                .dropped_files
                .iter()
                .filter_map(|f| f.path.clone())
                .collect()
        });
        for p in dropped {
            if p.is_dir() {
                // A tools folder is recognised by its executables; anything else
                // dropped is taken as the output folder.
                if has_tools(&p) {
                    self.opts.tools_dir = p.display().to_string();
                    self.status = tr("Carpeta de herramientas actualizada.").into();
                } else if dir_has_wads(&p) {
                    self.opts.wad_dir = p.display().to_string();
                    self.status = tr("Carpeta de WADs actualizada.").into();
                } else {
                    self.opts.output_dir = p.display().to_string();
                    self.status = tr("Carpeta de salida actualizada.").into();
                }
            } else if p
                .extension()
                .and_then(|x| x.to_str())
                .map(|x| x.eq_ignore_ascii_case("map"))
                .unwrap_or(false)
            {
                self.opts.map_path = p.display().to_string();
                self.status = tr("Mapa cargado.").into();
                self.tab = Tab::Compile;
            }
        }
    }

    // ---------------- tabs ----------------

    fn ui_projects(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        card(
            ui,
            tr("Proyectos"),
            tr("cada uno guarda su mapa, sus carpetas y todas las opciones"),
            |ui| {
                ui.horizontal(|ui| {
                    let btn_w = 200.0;
                    let field_w = (ui.available_width() - btn_w - 16.0).max(120.0);
                    ui.add(
                        egui::TextEdit::singleline(&mut self.new_name)
                            .desired_width(field_w)
                            .hint_text(tr("nombre del proyecto (vacío = el del mapa)")),
                    );
                    let btn =
                        egui::Button::new(RichText::new(tr("Guardar como proyecto")).strong())
                            .min_size(egui::vec2(btn_w, 26.0))
                            .fill(ACCENT_DEEP)
                            .stroke(egui::Stroke::new(1.0_f32, ACCENT));
                    if ui
                        .add(btn)
                        .on_hover_text(tr(
                            "Crea un proyecto con lo que tienes cargado ahora: mapa, \
                             carpetas y todas las opciones de las demás pestañas.",
                        ))
                        .clicked()
                    {
                        let name = if self.new_name.trim().is_empty() {
                            projects::name_from_map(&self.opts.map_path)
                        } else {
                            projects::sanitize_name(&self.new_name)
                        };
                        let opts = self.opts.clone();
                        self.create_project(&name, opts);
                    }
                });

                ui.add_space(8.0);

                if self.lib.projects.is_empty() {
                    ui.label(
                        RichText::new(tr(
                            "Todavía no hay ninguno. Carga un .map en la pestaña Compilar, \
                             ajusta lo que quieras y guárdalo aquí con un nombre: zm_hola, \
                             de_dust_beta3, lo que sea.",
                        ))
                        .color(MUTED)
                        .small(),
                    );
                    return;
                }

                // A filter earns its place once the list stops fitting at a
                // glance; below that it is one more thing in the way.
                if self.lib.projects.len() > 8 {
                    ui.horizontal(|ui| {
                        ui.add(
                            egui::TextEdit::singleline(&mut self.project_filter)
                                .desired_width(ui.available_width() - 90.0)
                                .hint_text(tr("filtrar por nombre o mapa...")),
                        );
                        if ui.button(tr("Limpiar")).clicked() {
                            self.project_filter.clear();
                        }
                    });
                    ui.add_space(6.0);
                }

                let needle = self.project_filter.to_lowercase();
                let shown: Vec<(usize, String, String, u64)> = self
                    .lib
                    .projects
                    .iter()
                    .enumerate()
                    .map(|(i, p)| (i, p.name.clone(), p.map_name(), p.last_used))
                    .filter(|(_, name, map, _)| {
                        needle.is_empty()
                            || name.to_lowercase().contains(&needle)
                            || map.to_lowercase().contains(&needle)
                    })
                    .collect();

                if shown.is_empty() {
                    ui.label(
                        RichText::new(tr("Ningún proyecto coincide con el filtro."))
                            .color(MUTED)
                            .small(),
                    );
                    return;
                }

                // No inner scroll area: the page scrolls, so every project is
                // reachable the same way as everything else on the tab. Columns
                // as soon as there is room, because a list of short names down
                // one side wastes most of the width.
                let avail = ui.available_width();
                let cols = if avail >= 1000.0 {
                    3
                } else if avail >= 620.0 {
                    2
                } else {
                    1
                };
                // Cards need visible air between them; at the default spacing
                // they read as one block.
                let gap = 18.0;
                let cell_w = ((avail - gap * (cols as f32 - 1.0)) / cols as f32).max(200.0);
                let cell_h = 38.0;

                let mut load: Option<usize> = None;
                for chunk in shown.chunks(cols) {
                    ui.horizontal(|ui| {
                        ui.spacing_mut().item_spacing.x = gap;
                        for (i, name, map, used) in chunk {
                            let i = *i;
                            let is_active = self.active == Some(i);
                            let is_selected = self.selected == Some(i);

                            // The row is allocated as one clickable rectangle
                            // first, then painted and filled in. Doing it this
                            // way means the whole card answers the click, not
                            // just whatever label happens to be under the
                            // cursor, and the hover highlight makes it obvious
                            // that the thing is clickable at all.
                            let resp = ui.allocate_response(
                                egui::vec2(cell_w, cell_h),
                                egui::Sense::click(),
                            );
                            let hovered = resp.hovered();
                            let fill = if is_selected {
                                ACCENT_DEEP
                            } else if hovered {
                                CARD_HI
                            } else {
                                CARD
                            };
                            let border = if is_active {
                                ACCENT
                            } else if hovered || is_selected {
                                ACCENT.linear_multiply(0.6)
                            } else {
                                LINE
                            };
                            ui.painter().rect(
                                resp.rect,
                                ROUND,
                                fill,
                                egui::Stroke::new(1.0_f32, border),
                            );

                            let inner = resp.rect.shrink2(egui::vec2(12.0, 6.0));
                            ui.allocate_ui_at_rect(inner, |ui| {
                                ui.horizontal(|ui| {
                                    ui.set_min_height(inner.height());
                                    // Button and map name first, from the right;
                                    // the project name takes what is left. A
                                    // truncating label claims the whole row, so
                                    // the other way round draws on top of it.
                                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                                        // A real button, so opening a project is
                                        // one click and never a guess.
                                        if ui
                                            .add(
                                                egui::Button::new(
                                                    RichText::new(if is_active {
                                                        tr("abierto")
                                                    } else {
                                                        tr("Abrir")
                                                    })
                                                    .small(),
                                                )
                                                .small()
                                                .fill(if is_active {
                                                    ACCENT.linear_multiply(0.25)
                                                } else {
                                                    CARD_HI
                                                })
                                                .stroke(egui::Stroke::new(1.0_f32, LINE)),
                                            )
                                            .clicked()
                                        {
                                            load = Some(i);
                                        }
                                        // The map name is secondary, so it never
                                        // takes more than a third of the card:
                                        // the project's own name is what the
                                        // user is looking for and must not end
                                        // up as an ellipsis.
                                        let map_w =
                                            ((inner.width() * 0.34) - 8.0).clamp(0.0, 130.0);
                                        if map_w > 50.0 && ui.available_width() > map_w + 60.0 {
                                            ui.allocate_ui_with_layout(
                                                egui::vec2(map_w, inner.height()),
                                                Layout::right_to_left(Align::Center),
                                                |ui| {
                                                    ui.add(
                                                        egui::Label::new(
                                                            RichText::new(map).color(MUTED).small(),
                                                        )
                                                        .truncate()
                                                        .selectable(false),
                                                    );
                                                },
                                            );
                                        }

                                        ui.with_layout(
                                            Layout::left_to_right(Align::Center),
                                            |ui| {
                                                ui.add(
                                                    egui::Label::new(
                                                        RichText::new(name)
                                                            .color(if is_selected || is_active {
                                                                egui::Color32::WHITE
                                                            } else {
                                                                TEXT
                                                            })
                                                            .strong(),
                                                    )
                                                    .truncate()
                                                    .selectable(false),
                                                );
                                            },
                                        );
                                    });
                                });
                            });

                            if resp.clicked() {
                                self.selected = Some(i);
                            }
                            if resp.double_clicked() {
                                load = Some(i);
                            }
                            let age = fmt_unix_age(*used);
                            let _ = resp.on_hover_text(if age.is_empty() {
                                tr("Click para elegirlo · doble click para abrirlo").to_string()
                            } else {
                                tf!(
                                    "Usado {age}. Click para elegirlo, doble click para abrirlo.",
                                    age
                                )
                            });
                        }
                    });
                    ui.add_space(gap * 0.7);
                }
                if let Some(i) = load {
                    self.load_project(i);
                }

                ui.add_space(6.0);

                let Some(sel) = self.selected else {
                    ui.label(
                        RichText::new(tr("Elige un proyecto de la lista."))
                            .color(MUTED)
                            .small(),
                    );
                    return;
                };

                // Rename happens in place, right above the buttons.
                let mut commit_rename: Option<String> = None;
                let mut cancel_rename = false;
                if let Some((idx, buf)) = &mut self.rename_buf {
                    if *idx == sel {
                        ui.horizontal(|ui| {
                            let w = (ui.available_width() - 170.0).max(120.0);
                            let r = ui.add(
                                egui::TextEdit::singleline(buf)
                                    .desired_width(w)
                                    .hint_text(tr("nuevo nombre")),
                            );
                            let entered =
                                r.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                            if entered || ui.button(tr("Aceptar")).clicked() {
                                commit_rename = Some(buf.clone());
                            }
                            if ui.button(tr("Cancelar")).clicked() {
                                cancel_rename = true;
                            }
                        });
                        ui.add_space(6.0);
                    }
                }
                if cancel_rename {
                    self.rename_buf = None;
                }
                if let Some(wanted) = commit_rename {
                    let wanted = projects::sanitize_name(&wanted);
                    if self.lib.name_taken(&wanted, Some(sel)) {
                        self.status = tf!("Ya hay un proyecto llamado '{wanted}'.", wanted);
                    } else {
                        // Sorting invalidates every numeric index, not just the
                        // one being renamed. Preserve both identities by name
                        // and resolve them again after the sort.
                        let active_name = self.active.map(|index| {
                            if index == sel {
                                wanted.clone()
                            } else {
                                self.lib.projects[index].name.clone()
                            }
                        });
                        self.lib.projects[sel].name = wanted.clone();
                        self.lib.projects[sel].opts.project_name = wanted.clone();
                        if self.active == Some(sel) {
                            self.opts.project_name = wanted.clone();
                        }
                        self.lib.sort_by_name();
                        self.active = active_name
                            .as_deref()
                            .and_then(|name| self.lib.index_of(name));
                        self.selected = self.lib.index_of(&wanted);
                        self.rename_buf = None;
                        self.status = tf!("Renombrado a '{wanted}'.", wanted);
                        self.save_library();
                    }
                }

                ui.horizontal_wrapped(|ui| {
                    if ui
                        .button(RichText::new(tr("Abrir")).strong())
                        .on_hover_text(tr("Carga su mapa y todas sus opciones"))
                        .clicked()
                    {
                        self.load_project(sel);
                    }
                    if ui.button(tr("Renombrar")).clicked() {
                        self.rename_buf = Some((sel, self.lib.projects[sel].name.clone()));
                    }
                    if ui.button(tr("Duplicar")).clicked() {
                        let src = self.lib.projects[sel].clone();
                        self.create_project(&src.name, src.opts);
                    }
                    if ui
                        .button(tr("Actualizar con lo actual"))
                        .on_hover_text(tr(
                            "Pisa las opciones guardadas del proyecto con las que tienes \
                             en pantalla ahora.",
                        ))
                        .clicked()
                    {
                        self.lib.projects[sel].opts = self.opts.clone();
                        self.lib.projects[sel].last_used = projects::now_secs();
                        self.status =
                            tf!("'{name}' actualizado.", name = self.lib.projects[sel].name);
                        self.save_library();
                    }

                    if self.confirm_delete == Some(sel) {
                        let del =
                            egui::Button::new(RichText::new(tr("Confirmar borrado")).strong())
                                .fill(ERR.linear_multiply(0.35))
                                .stroke(egui::Stroke::new(1.0_f32, ERR));
                        if ui.add(del).clicked() {
                            self.delete_project(sel);
                        }
                        if ui.button("No").clicked() {
                            self.confirm_delete = None;
                        }
                    } else if ui
                        .button(RichText::new(tr("Borrar")).color(ERR))
                        .on_hover_text(tr(
                            "Borra el proyecto de la lista. No toca ningún archivo del mapa.",
                        ))
                        .clicked()
                    {
                        self.confirm_delete = Some(sel);
                    }
                });
            },
        );

        let Some(sel) = self.selected else { return };
        let (name, opts) = {
            let p = &self.lib.projects[sel];
            (p.name.clone(), p.opts.clone())
        };

        card(ui, &name, tr("lo que guarda este proyecto"), |ui| {
            let rows = [
                (tr("Mapa"), opts.map_path.clone()),
                (tr("Herramientas"), opts.tools_dir.clone()),
                (tr("Carpeta de salida"), opts.output_dir.clone()),
                (tr("Carpeta de WADs"), opts.wad_dir.clone()),
            ];
            for (label, value) in rows {
                row(ui, m, label, "", None, |ui| {
                    let shown = if value.trim().is_empty() {
                        RichText::new(tr("(sin definir)")).color(FAINT).small()
                    } else {
                        RichText::new(value.clone()).color(TEXT).small()
                    };
                    ui.add(egui::Label::new(shown).truncate())
                        .on_hover_text(value);
                });
            }
            ui.add_space(4.0);
            ui.label(
                RichText::new(format!(
                    "VIS {} · {} · bounce {} · skylevel {} · {}",
                    opts.vis_quality.label(),
                    if opts.rad_fast {
                        tr("RAD rápido")
                    } else if opts.extra_sampling {
                        tr("RAD con -extra")
                    } else {
                        tr("RAD sin -extra")
                    },
                    opts.bounce,
                    opts.skylevel,
                    if opts.pre25 {
                        "-pre25"
                    } else {
                        tr("sin -pre25")
                    },
                ))
                .color(MUTED)
                .small(),
            );
        });
    }

    /// What is sitting in the project's folder right now: the compile's output,
    /// its logs, and the scratch files worth deleting.
    fn ui_project_files(&mut self, ui: &mut egui::Ui) {
        self.refresh_files(false);

        let Some(dir) = self.files_dir.clone() else {
            card(ui, tr("Carpeta del proyecto"), "", |ui| {
                ui.label(
                    RichText::new(tr("Todavía no hay una carpeta válida que mirar."))
                        .color(MUTED)
                        .small(),
                );
            });
            return;
        };

        let junk: Vec<PathBuf> = self
            .files
            .iter()
            .filter(|f| f.kind == FileKind::Intermediate)
            .map(|f| f.path.clone())
            .collect();
        let junk_bytes: u64 = self
            .files
            .iter()
            .filter(|f| f.kind == FileKind::Intermediate)
            .map(|f| f.size)
            .sum();
        let total: u64 = self.files.iter().map(|f| f.size).sum();
        let subtitle = tf!(
            "{count} archivos · {size}",
            count = self.files.len(),
            size = projects::fmt_size(total)
        );

        card(ui, tr("Carpeta del proyecto"), &subtitle, |ui| {
            let path_text = dir.display().to_string();
            ui.add(egui::Label::new(RichText::new(&path_text).color(MUTED).small()).truncate())
                .on_hover_text(&path_text);
            ui.add_space(6.0);

            let mut do_refresh = false;
            let mut do_clean = false;
            ui.horizontal_wrapped(|ui| {
                if ui.button(tr("Abrir carpeta")).clicked() {
                    open_in_explorer(&dir);
                }
                if ui.button(tr("Actualizar")).clicked() {
                    do_refresh = true;
                }
                // In the same left-to-right flow as the other two: pinning this
                // one to the right edge made it sit on top of "Actualizar" as
                // soon as the panel was narrow.
                if !junk.is_empty() {
                    if self.confirm_clean {
                        let btn = egui::Button::new(RichText::new(tr("Confirmar")).strong())
                            .fill(ERR.linear_multiply(0.35))
                            .stroke(egui::Stroke::new(1.0_f32, ERR));
                        if ui.add(btn).clicked() {
                            do_clean = true;
                        }
                        if ui.button("No").clicked() {
                            self.confirm_clean = false;
                        }
                    } else if ui
                        .button(tf!(
                            "Limpiar intermedios ({count}, {size})",
                            count = junk.len(),
                            size = projects::fmt_size(junk_bytes)
                        ))
                        .on_hover_text(tr(
                            "Borra .p0 a .p3, .lin, .pts, .wa_, .ext y .max. El .map, \
                             el .bsp y los logs no se tocan.",
                        ))
                        .clicked()
                    {
                        self.confirm_clean = true;
                    }
                }
            });

            if do_clean {
                let mut removed = 0;
                for p in &junk {
                    if std::fs::remove_file(p).is_ok() {
                        removed += 1;
                    }
                }
                self.status = tf!("Borrados {removed} archivos intermedios.", removed);
                self.confirm_clean = false;
                do_refresh = true;
            }
            if do_refresh {
                self.refresh_files(true);
            }

            ui.add_space(8.0);

            if self.files.is_empty() {
                ui.label(
                    RichText::new(tr("La carpeta está vacía."))
                        .color(MUTED)
                        .small(),
                );
                return;
            }

            // In-place rename of the selected file.
            let mut commit_rename: Option<(PathBuf, String)> = None;
            let mut cancel_rename = false;
            if let Some((path, buf)) = &mut self.file_rename {
                let old_name = path
                    .file_name()
                    .and_then(|n| n.to_str())
                    .unwrap_or("")
                    .to_string();
                ui.horizontal(|ui| {
                    ui.label(
                        RichText::new(tf!("Renombrar {old_name}:", old_name))
                            .color(TEXT)
                            .small(),
                    );
                    let w = (ui.available_width() - 170.0).max(120.0);
                    let r = ui.add(
                        egui::TextEdit::singleline(buf)
                            .desired_width(w)
                            .hint_text(tr("nuevo nombre con extensión")),
                    );
                    let entered = r.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                    if entered || ui.button(tr("Aceptar")).clicked() {
                        commit_rename = Some((path.clone(), buf.clone()));
                    }
                    if ui.button(tr("Cancelar")).clicked() {
                        cancel_rename = true;
                    }
                });
                ui.add_space(6.0);
            }
            if cancel_rename {
                self.file_rename = None;
            }
            if let Some((from, wanted)) = commit_rename {
                self.rename_file(&from, &wanted);
                do_refresh = true;
            }

            // Deleting a real file gets its own confirmation bar, not a menu
            // item that acts on the first click.
            let mut confirmed_delete: Option<PathBuf> = None;
            if let Some(path) = self.file_delete.clone() {
                let name = path
                    .file_name()
                    .and_then(|n| n.to_str())
                    .unwrap_or("?")
                    .to_string();
                let source_map = self
                    .selected
                    .and_then(|index| self.lib.projects.get(index))
                    .map(|project| project.opts.map_path.as_str())
                    .unwrap_or(self.opts.map_path.as_str());
                let is_source = same_file(&path, Path::new(source_map.trim()));
                egui::Frame::none()
                    .fill(ERR.linear_multiply(0.18))
                    .stroke(egui::Stroke::new(1.0_f32, ERR))
                    .rounding(ROUND)
                    .inner_margin(egui::Margin::symmetric(10.0, 8.0))
                    .show(ui, |ui| {
                        ui.set_width(ui.available_width());
                        ui.label(
                            RichText::new(if is_source {
                                tf!("¿Borrar {name}? ES EL .MAP FUENTE DE ESTE PROYECTO.", name)
                            } else {
                                tf!("¿Borrar {name}? No va a la papelera.", name)
                            })
                            .color(if is_source { ERR } else { TEXT })
                            .strong(),
                        );
                        ui.add_space(4.0);
                        ui.horizontal(|ui| {
                            let btn = egui::Button::new(RichText::new(tr("Sí, borrar")).strong())
                                .fill(ERR.linear_multiply(0.35))
                                .stroke(egui::Stroke::new(1.0_f32, ERR));
                            if ui.add(btn).clicked() {
                                confirmed_delete = Some(path.clone());
                            }
                            if ui.button(tr("Cancelar")).clicked() {
                                self.file_delete = None;
                            }
                        });
                    });
                ui.add_space(6.0);
            }
            if let Some(path) = confirmed_delete {
                let name = path
                    .file_name()
                    .and_then(|n| n.to_str())
                    .unwrap_or("?")
                    .to_string();
                self.status = match std::fs::remove_file(&path) {
                    Ok(()) => tf!("{name} borrado.", name),
                    Err(e) => tf!("No pude borrar {name}: {e}", name, e),
                };
                if self.file_sel.as_deref() == Some(path.as_path()) {
                    self.file_sel = None;
                }
                self.file_delete = None;
                do_refresh = true;
            }

            // The panel is as tall as the window, so the list simply fills it
            // and scrolls when there is more. auto_shrink on the vertical axis
            // keeps a short list from being stretched into a scrollbox.
            let row_h = 24.0;
            let scroll = egui::ScrollArea::vertical()
                .id_source("project_files")
                .auto_shrink([false, true]);

            let mut open_file: Option<PathBuf> = None;
            let mut reveal_file: Option<PathBuf> = None;
            let mut select_file: Option<PathBuf> = None;
            let mut rename_file: Option<PathBuf> = None;
            let mut delete_file: Option<PathBuf> = None;
            let mut copy_path: Option<String> = None;

            // Buttons for whatever is marked, so the actions are visible
            // instead of hiding behind a right click.
            if let Some(sel) = self.file_sel.clone() {
                if self.files.iter().any(|f| f.path == sel) {
                    let name = sel
                        .file_name()
                        .and_then(|n| n.to_str())
                        .unwrap_or("?")
                        .to_string();
                    // One quiet strip, not a card inside a card: the file on the
                    // left, its actions on the right, everything on one line.
                    egui::Frame::none()
                        .fill(CARD_HI)
                        .rounding(ROUND)
                        .inner_margin(egui::Margin::symmetric(10.0, 6.0))
                        .show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            // Name on its own line, buttons underneath. Five
                            // buttons and a file name do not fit across a side
                            // panel: sharing the line either overlapped the
                            // text or squeezed it down to an ellipsis.
                            ui.add(
                                egui::Label::new(
                                    RichText::new(&name).color(TEXT).monospace().size(11.5),
                                )
                                .truncate()
                                .selectable(false),
                            )
                            .on_hover_text(sel.display().to_string());
                            ui.add_space(6.0);
                            ui.horizontal_wrapped(|ui| {
                                ui.spacing_mut().item_spacing = egui::vec2(6.0, 4.0);
                                if ui.small_button(tr("Abrir")).clicked() {
                                    open_file = Some(sel.clone());
                                }
                                if ui
                                    .small_button(tr("Mostrar"))
                                    .on_hover_text(tr("Abrir la carpeta con el archivo marcado"))
                                    .clicked()
                                {
                                    reveal_file = Some(sel.clone());
                                }
                                if ui
                                    .small_button(tr("Ruta"))
                                    .on_hover_text(tr("Copiar la ruta completa"))
                                    .clicked()
                                {
                                    copy_path = Some(sel.display().to_string());
                                }
                                if ui.small_button(tr("Renombrar")).clicked() {
                                    rename_file = Some(sel.clone());
                                }
                                if ui
                                    .add(
                                        egui::Button::new(RichText::new(tr("Borrar")).color(ERR))
                                            .small(),
                                    )
                                    .clicked()
                                {
                                    delete_file = Some(sel.clone());
                                }
                            });
                        });
                    ui.add_space(8.0);
                }
            }

            scroll.show(ui, |ui| {
                for f in &self.files {
                    let selected = self.file_sel.as_deref() == Some(f.path.as_path());
                    let color = match f.kind {
                        FileKind::Bsp => OK,
                        FileKind::Map => ACCENT,
                        FileKind::Log => WARN,
                        FileKind::Intermediate => FAINT,
                        _ => MUTED,
                    };

                    // Same shape as the project cards: reserve the row as one
                    // clickable rectangle, then paint into it. Wrapping labels
                    // in a frame and asking the frame for clicks does not work
                    // - the click lands on whatever label is under the cursor
                    // and the row never answers.
                    let resp = ui.allocate_response(
                        egui::vec2(ui.available_width(), row_h),
                        egui::Sense::click(),
                    );
                    let hovered = resp.hovered();
                    if selected || hovered {
                        ui.painter().rect_filled(
                            resp.rect,
                            4.0,
                            if selected { ACCENT_DEEP } else { CARD_HI },
                        );
                    }

                    // Fixed columns, all vertically centred on the row: a dot
                    // for the file type, the name, then size and age in
                    // right-aligned cells of their own so they line up down the
                    // list instead of drifting with the text length.
                    let mid = resp.rect.center().y;
                    ui.painter().circle_filled(
                        egui::pos2(resp.rect.left() + 12.0, mid),
                        3.5,
                        color,
                    );

                    let size_w = 66.0;
                    let age_w = 86.0;
                    let name_rect = egui::Rect::from_min_max(
                        egui::pos2(resp.rect.left() + 24.0, resp.rect.top()),
                        egui::pos2(
                            (resp.rect.right() - size_w - age_w - 14.0)
                                .max(resp.rect.left() + 60.0),
                            resp.rect.bottom(),
                        ),
                    );
                    let size_rect = egui::Rect::from_min_max(
                        egui::pos2(resp.rect.right() - size_w - age_w - 8.0, resp.rect.top()),
                        egui::pos2(resp.rect.right() - age_w - 8.0, resp.rect.bottom()),
                    );
                    let age_rect = egui::Rect::from_min_max(
                        egui::pos2(resp.rect.right() - age_w - 6.0, resp.rect.top()),
                        egui::pos2(resp.rect.right() - 6.0, resp.rect.bottom()),
                    );

                    let mut cell = |rect: egui::Rect, align: Align, text: RichText| {
                        ui.allocate_ui_at_rect(rect, |ui| {
                            ui.with_layout(
                                if align == Align::Min {
                                    Layout::left_to_right(Align::Center)
                                } else {
                                    Layout::right_to_left(Align::Center)
                                },
                                |ui| {
                                    ui.set_min_height(rect.height());
                                    ui.add(egui::Label::new(text).truncate().selectable(false));
                                },
                            );
                        });
                    };

                    cell(
                        name_rect,
                        Align::Min,
                        RichText::new(&f.name)
                            .color(if selected { egui::Color32::WHITE } else { TEXT })
                            .monospace()
                            .size(11.5),
                    );
                    cell(
                        size_rect,
                        Align::Max,
                        RichText::new(projects::fmt_size(f.size))
                            .color(MUTED)
                            .small(),
                    );
                    if let Some(t) = f.modified {
                        cell(
                            age_rect,
                            Align::Max,
                            RichText::new(projects::fmt_age(t)).color(FAINT).small(),
                        );
                    }

                    if resp.clicked() {
                        select_file = Some(f.path.clone());
                    }
                    if resp.double_clicked() {
                        open_file = Some(f.path.clone());
                    }
                    // The name column truncates on a narrow panel, so the whole
                    // thing lives in the tooltip.
                    let kind = f.kind.label();
                    let hover = resp.on_hover_text(format!(
                        "{}{}\n{}",
                        f.name,
                        if kind.is_empty() {
                            String::new()
                        } else {
                            format!("  ({kind})")
                        },
                        tr("Click marca · doble click abre · click derecho para más")
                    ));

                    hover.context_menu(|ui| {
                        // Right-clicking a row acts on that row, whatever was
                        // selected before.
                        select_file = Some(f.path.clone());
                        ui.set_min_width(190.0);
                        if ui.button(tr("Abrir")).clicked() {
                            open_file = Some(f.path.clone());
                            ui.close_menu();
                        }
                        if ui.button(tr("Mostrar en la carpeta")).clicked() {
                            reveal_file = Some(f.path.clone());
                            ui.close_menu();
                        }
                        if ui.button(tr("Copiar ruta")).clicked() {
                            copy_path = Some(f.path.display().to_string());
                            ui.close_menu();
                        }
                        ui.separator();
                        if ui.button(tr("Renombrar")).clicked() {
                            rename_file = Some(f.path.clone());
                            ui.close_menu();
                        }
                        if ui
                            .button(RichText::new(tr("Borrar")).color(ERR))
                            .on_hover_text(tr("Pide confirmación antes de borrar"))
                            .clicked()
                        {
                            delete_file = Some(f.path.clone());
                            ui.close_menu();
                        }
                    });
                }
            });

            if let Some(p) = select_file {
                self.file_sel = Some(p);
            }
            if let Some(p) = open_file {
                open_in_explorer(&p);
            }
            if let Some(p) = reveal_file {
                reveal_in_explorer(&p);
            }
            if let Some(text) = copy_path {
                ui.output_mut(|o| o.copied_text = text);
                self.status = tr("Ruta copiada.").to_string();
            }
            if let Some(p) = rename_file {
                let current = p
                    .file_name()
                    .and_then(|n| n.to_str())
                    .unwrap_or("")
                    .to_string();
                self.file_sel = Some(p.clone());
                self.file_rename = Some((p, current));
                self.file_delete = None;
            }
            if let Some(p) = delete_file {
                self.file_sel = Some(p.clone());
                self.file_delete = Some(p);
                self.file_rename = None;
            }
            if do_refresh {
                self.refresh_files(true);
            }
        });
    }

    /// Renames a file inside its own folder. Anything that looks like a path
    /// is refused: this box is for a name, not for moving files around.
    fn rename_file(&mut self, from: &Path, wanted: &str) {
        let wanted = wanted.trim();
        if wanted.is_empty() {
            self.status = tr("El nombre no puede quedar vacío.").to_string();
            return;
        }
        if wanted.contains(['/', '\\', ':']) {
            self.status = tr("Solo el nombre, sin carpetas.").to_string();
            return;
        }
        let Some(dir) = from.parent() else {
            self.status = tr("No pude determinar la carpeta.").to_string();
            return;
        };
        let to = dir.join(wanted);
        if to == from {
            self.file_rename = None;
            return;
        }
        if to.exists() {
            self.status = tf!("Ya existe {wanted} en esa carpeta.", wanted);
            return;
        }
        let selected_source = self.selected.filter(|index| {
            self.lib
                .projects
                .get(*index)
                .map(|project| same_file(from, Path::new(project.opts.map_path.trim())))
                .unwrap_or(false)
        });
        match std::fs::rename(from, &to) {
            Ok(()) => {
                if let Some(index) = selected_source {
                    let new_path = to.display().to_string();
                    self.lib.projects[index].opts.map_path = new_path.clone();
                    if self.active == Some(index) {
                        self.opts.map_path = new_path;
                    }
                    self.dirty_since = Some(Instant::now());
                    self.checks.checked_at = None;
                }
                self.status = tf!(
                    "{old} renombrado a {wanted}.",
                    old = from.file_name().and_then(|n| n.to_str()).unwrap_or("?"),
                    wanted
                );
                self.file_sel = Some(to);
                self.file_rename = None;
            }
            Err(e) => self.status = tf!("No pude renombrar: {e}", e),
        }
    }

    fn ui_compile(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        card(ui, tr("Archivos"), tr("qué compilar y con qué"), |ui| {
            row(
                ui,
                m,
                tr("Mapa (.map)"),
                tr(
                    "El archivo fuente que exporta tu editor (J.A.C.K., Hammer). También \
                 puedes arrastrarlo sobre la ventana.\n\n\
                 Los .bsp, .prt y logs se generan al lado de este archivo, salvo que \
                 definas una carpeta de salida.",
                ),
                None,
                |ui| {
                    let ok = self.checks.map_ok;
                    path_row(
                        ui,
                        m,
                        &mut self.opts.map_path,
                        Some(ok),
                        tr("Buscar"),
                        || pick_file(tr("Mapa"), "map"),
                        false,
                    );
                },
            );

            row(
                ui,
                m,
                tr("Herramientas"),
                tr(
                    "La carpeta con sdHLCSG, sdHLBSP, sdHLVIS y sdHLRAD. Si compilaste \
                 este repo, es la carpeta 'tools'. La GUI la busca sola al arrancar.\n\n\
                 OJO: si la apuntas a la carpeta de otro programa (JACK, Hammer, una \
                 instalación vieja), actualizar la app NO actualiza esos binarios. La app \
                 solo reemplaza el 'tools' que tiene al lado. Si eso pasa te avisamos aquí \
                 abajo.",
                ),
                None,
                |ui| {
                    let ok = self.checks.tools_ok;
                    path_row(
                        ui,
                        m,
                        &mut self.opts.tools_dir,
                        Some(ok),
                        tr("Buscar"),
                        pick_dir,
                        false,
                    );
                },
            );

            if let Some(bundled) = self.checks.tools_stale.clone() {
                hint(
                    ui,
                    m,
                    tr(
                        "Estas herramientas son más viejas que las que trae esta versión de la \
                     app. Actualizar la app no toca una carpeta que apunta a otro lado, así \
                     que compilarías con los binarios viejos y sin las opciones nuevas",
                    ),
                    WARN,
                );
                ui.horizontal(|ui| {
                    ui.add_space(m.label_w + 10.0);
                    if ui.button(tr("Usar las que trae la app")).clicked() {
                        self.opts.tools_dir = bundled.display().to_string();
                        self.status = tr("Ahora se usan las herramientas de la app").to_string();
                    }
                    if ui.button(tr("Copiar las nuevas ahí")).clicked() {
                        let to = PathBuf::from(self.opts.tools_dir.trim());
                        self.status = match copy_bundled_tools(&bundled, &to) {
                            Ok(n) => {
                                // Force the check to run again against the files
                                // that are now there.
                                self.checks.tools_key.clear();
                                tf!("{n} archivos copiados a {path}", n, path = to.display())
                            }
                            Err(e) => tf!("No pude copiar: {e}", e),
                        };
                    }
                });
                ui.add_space(2.0);
            }

            row(
                ui,
                m,
                tr("Carpeta de salida"),
                tr(
                    "Dónde queda el .bsp. Si la dejas vacía, el .bsp se genera junto al .map \
                 (y si 'Carpeta por proyecto' está activada, la basura del compilado va a \
                 una subcarpeta 'intermedios' ahí mismo).\n\n\
                 Si la indicas, se copia el .map ahí y se compila esa copia: el .bsp, el \
                 .prt, los logs y los intermedios (.p0 a .p3) quedan todos en esa carpeta \
                 y tu carpeta de trabajo no se ensucia. El .map original nunca se toca.",
                ),
                Some(tr("recomendado")),
                |ui| {
                    let ok = (!self.opts.output_dir.trim().is_empty())
                        .then(|| Path::new(self.opts.output_dir.trim()).is_dir());
                    path_row(
                        ui,
                        m,
                        &mut self.opts.output_dir,
                        ok,
                        tr("Buscar"),
                        pick_dir,
                        true,
                    );
                },
            );

            row(
                ui,
                m,
                tr("Carpeta de WADs"),
                tr("Dónde tienes tus .wad. Sirve para dos cosas:\n\n\
                 1) Se le pasa a RAD como -waddir para que encuentre las texturas al \
                 calcular la luz.\n\
                 2) Si activas la opción de abajo, la lista de WADs del mapa se reescribe \
                 para apuntar a esta carpeta."),
                None,
                |ui| {
                    let ok = (!self.opts.wad_dir.trim().is_empty())
                        .then(|| Path::new(self.opts.wad_dir.trim()).is_dir());
                    path_row(
                        ui,
                        m,
                        &mut self.opts.wad_dir,
                        ok,
                        tr("Buscar"),
                        pick_dir,
                        true,
                    );
                },
            );

            toggle_row(
                ui,
                m,
                tr("Carpeta por proyecto"),
                tr(
                    "Con esto activado, la carpeta de salida no se llena de archivos sueltos: \
                 se crea dentro una carpeta con el nombre del proyecto (o el del mapa si no \
                 hay proyecto), y dentro de esa, una subcarpeta 'intermedios'.\n\n\
                 El compilado corre en 'intermedios', así que TODO lo que ensucian las \
                 herramientas queda ahí: la copia del .map, los logs, el .prt, los .p0 a \
                 .p3, el .lin y el .pts. Al terminar bien, el .bsp se mueve solo un nivel \
                 arriba.\n\n\
                 Resultado: en la carpeta del proyecto ves el .bsp y nada más. Puedes \
                 apuntar diez mapas a la misma carpeta de salida sin que se mezclen.\n\n\
                 Sin carpeta de salida también sirve: no se crea carpeta de proyecto (el \
                 .bsp sigue quedando junto al .map, donde lo esperas), pero sí la \
                 subcarpeta 'intermedios' al lado, así tu carpeta de fuentes no se ensucia.",
                ),
                Some(tr("recomendado")),
                &mut self.opts.organize_output,
            );

            // Shown with and without an output folder: the layout applies in
            // both cases, and leaving the hint hidden made the toggle look like
            // it did nothing.
            let text = match (self.opts.uses_output_dir(), self.opts.organize_output) {
                (true, true) => self.opts.output_base().map(|base| {
                    let folder = base
                        .file_name()
                        .and_then(|n| n.to_str())
                        .unwrap_or("")
                        .to_string();
                    tf!(
                        "{folder}\\ para el .bsp, {folder}\\{work}\\ para logs e intermedios",
                        folder,
                        work = options::WORK_SUBDIR
                    )
                }),
                (true, false) => Some(tr("Todo suelto en la carpeta de salida").to_string()),
                (false, true) => Some(tf!(
                    "Sin carpeta de salida: el .bsp junto al .map, {work}\\ al lado para logs e \
                     intermedios",
                    work = options::WORK_SUBDIR
                )),
                (false, false) => {
                    Some(tr("Todo suelto junto al .map, mezclado con tus fuentes").to_string())
                }
            };
            if let Some(text) = text {
                hint(
                    ui,
                    m,
                    &text,
                    if self.opts.organize_output { OK } else { MUTED },
                );
            }

            toggle_row(
                ui,
                m,
                tr("WADs automáticos"),
                tr(
                    "Un .map guarda las rutas absolutas de los WADs de la máquina donde se \
                 hizo: 'C:/Users/Otro/...', o peor, rutas sin letra de unidad como \
                 '/Users/Admin/...', que Windows resuelve contra la unidad actual. Si el \
                 mapa vino de otra PC, de otro disco, o simplemente moviste tus WADs, CSG \
                 muere con 'Could not open wad file'.\n\n\
                 Con esto activado se revisa cada entrada de la lista antes de compilar: \
                 las que existen se dejan, las rotas se buscan por nombre de archivo en tu \
                 carpeta de WADs (incluidas subcarpetas), junto al .map y en la carpeta de \
                 herramientas. Siempre se agrega sdhlt.wad.\n\n\
                 Si aun así faltan texturas, se leen las que el mapa usa de verdad y se abre \
                 el índice de cada .wad de tus carpetas para ver cuál las tiene: se cargan \
                 sólo los que aportan algo. Puedes tener mil WADs en la carpeta; entran los \
                 que hacen falta y nada más. Tope de 500, dejando margen bajo el límite \
                 de 512 de este fork.\n\n\
                 La lista resultante se le pasa a CSG como -wadcfgfile, que hace que ignore \
                 la clave del mapa. Tu .map no se modifica y no hace falta carpeta de \
                 salida. Lo que no aparezca se avisa en el log en vez de matar el compilado.",
                ),
                Some(tr("recomendado")),
                &mut self.opts.auto_wads,
            );

            if self.opts.will_resolve_wads() {
                let msg = if self.opts.wad_dir.trim().is_empty() {
                    tr("Indica una carpeta de WADs para poder reubicar los que falten")
                } else {
                    tr("Las rutas rotas se buscan por nombre en esa carpeta")
                };
                hint(ui, m, msg, OK);
            } else {
                hint(
                    ui,
                    m,
                    tr("CSG usará las rutas del .map tal cual: riesgo de 'Could not open wad file'"),
                    WARN,
                );
            }
        });

        card(
            ui,
            tr("Preset"),
            tr("un punto de partida; después ajusta lo que quieras"),
            |ui| {
                ui.horizontal(|ui| {
                    let n = 4.0;
                    let w = ((ui.available_width() - ui.spacing().item_spacing.x * (n - 1.0)) / n)
                        .max(90.0);
                    for p in [
                        Preset::Draft,
                        Preset::Recommended,
                        Preset::Release,
                        Preset::Cinematic,
                    ] {
                        let active = p.is_active(&self.opts);
                        let btn = egui::Button::new(
                            RichText::new(p.label())
                                .color(if active { egui::Color32::WHITE } else { TEXT })
                                .strong(),
                        )
                        .min_size(egui::vec2(w, 30.0))
                        .fill(if active { ACCENT_DEEP } else { CARD_HI })
                        .stroke(egui::Stroke::new(
                            1.0_f32,
                            if active { ACCENT } else { LINE },
                        ));
                        if ui.add(btn).on_hover_text(p.summary()).clicked() {
                            p.apply(&mut self.opts);
                            self.status = tf!("Preset '{name}' aplicado.", name = p.label());
                        }
                    }
                });
                ui.add_space(6.0);
                let active_summary = [
                    Preset::Draft,
                    Preset::Recommended,
                    Preset::Release,
                    Preset::Cinematic,
                ]
                .into_iter()
                .find(|preset| preset.is_active(&self.opts))
                .map(Preset::summary)
                .unwrap_or(tr(
                    "Configuración personalizada: no coincide exactamente con ningún preset.",
                ));
                ui.label(RichText::new(active_summary).color(MUTED).small());
            },
        );

        card(
            ui,
            tr("Etapas"),
            tr("puedes saltar las que ya ejecutaste"),
            |ui| {
                ui.horizontal(|ui| {
                    let n = 4.0;
                    let w = ((ui.available_width() - ui.spacing().item_spacing.x * (n - 1.0)) / n)
                        .max(70.0);
                    let stages = [
                        (Stage::Csg, &mut self.opts.run_csg),
                        (Stage::Bsp, &mut self.opts.run_bsp),
                        (Stage::Vis, &mut self.opts.run_vis),
                        (Stage::Rad, &mut self.opts.run_rad),
                    ];
                    for (stage, flag) in stages {
                        let on = *flag;
                        let btn = egui::Button::new(
                            RichText::new(stage.name())
                                .color(if on { TEXT } else { FAINT })
                                .strong(),
                        )
                        .min_size(egui::vec2(w, 30.0))
                        .fill(if on { ACCENT_DEEP } else { CARD_HI })
                        .stroke(egui::Stroke::new(1.0_f32, if on { ACCENT } else { LINE }));
                        if ui.add(btn).on_hover_text(stage.purpose()).clicked() {
                            *flag = !on;
                        }
                    }
                });
                if self.enabled_stages() == 0 {
                    hint(
                        ui,
                        m,
                        tr("Activa al menos una etapa. Una ejecución vacía no produce nada."),
                        ERR,
                    );
                }
            },
        );

        card(ui, tr("Rendimiento y salida"), "", |ui| {
            let help = tr(
                "Usa la mitad de los hilos disponibles (mínimo uno), baja la prioridad y activa \
                 Vulkan automático para luz directa y transferencias. El 50 % de tiempo activo \
                 de la GPU es un objetivo medio. Puede haber picos más altos.",
            );
            if row(ui, m, tr("Uso moderado"), help, None, |ui| {
                ui.button(tr("CPU y GPU al 50 %")).on_hover_text(help)
            })
            .clicked()
            {
                let threads = std::thread::available_parallelism().map_or(1, |n| n.get());
                self.opts.use_moderate_resources(threads);
                self.status = tr("Uso moderado activado. Puedes ajustar el tiempo de GPU en RAD.")
                    .to_string();
            }
            row(
                ui,
                m,
                tr("Hilos"),
                tr(
                    "Con 0 las herramientas usan todos los hilos disponibles. Elige un número \
                     menor para dejar CPU libre mientras compilas.",
                ),
                Some(tr("0 = automático")),
                |ui| slider_u32(ui, m, &mut self.opts.threads, 0..=MAX_GUI_THREADS, 0.0),
            );
            toggle_row(
                ui,
                m,
                tr("Prioridad baja"),
                tr(
                    "Corre las herramientas con prioridad baja para que la PC siga usable \
                 mientras compila. Alarga un poco la compilación.",
                ),
                None,
                &mut self.opts.low_priority,
            );
            toggle_row(
                ui,
                m,
                tr("Chart de límites"),
                tr(
                    "Al final, cada herramienta imprime cuánto de cada límite del motor \
                 estás usando. Es como te enteras de que vas camino a un límite antes \
                 de chocarlo. Déjalo activado.",
                ),
                Some(tr("recomendado")),
                &mut self.opts.chart,
            );
            toggle_row(
                ui,
                m,
                tr("Salida detallada"),
                tr(
                    "Las herramientas imprimen mucho más sobre lo que hacen. Útil cuando \
                 algo falla y no sabes por qué; para uso normal solo ensucia el log.",
                ),
                None,
                &mut self.opts.verbose,
            );
        });

        self.ui_game_card(ui, m);

        let warnings = self.opts.warnings();
        if !warnings.is_empty() {
            card(
                ui,
                tr("Avisos"),
                tr("cosas que probablemente no quieras"),
                |ui| {
                    for w in &warnings {
                        ui.horizontal_top(|ui| {
                            ui.label(RichText::new("•").color(WARN));
                            ui.label(RichText::new(w).color(WARN).small());
                        });
                    }
                },
            );
        }

        // The exact command lines. Useful for scripting a compile, and for
        // understanding what a preset actually changed.
        card(
            ui,
            tr("Línea de comandos"),
            tr("lo que se va a ejecutar"),
            |ui| {
                ui.checkbox(&mut self.show_command, tr("Mostrar"));
                if self.show_command {
                    ui.add_space(4.0);
                    let mut text =
                        CompilePlan::preview(&self.opts, self.lib.game.mod_dir().as_deref());
                    if text.is_empty() {
                        text = tr("(ninguna etapa seleccionada)").to_string();
                    }
                    ui.label(RichText::new(text.trim_end()).monospace().color(MUTED));
                    if ui.button(tr("Copiar")).clicked() {
                        ui.output_mut(|o| o.copied_text = text);
                    }
                }
            },
        );
    }

    fn ui_csg(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        card(
            ui,
            "CSG",
            tr("recorta brushes y resuelve texturas; centésimas de segundo"),
            |ui| {
                toggle_row(
                    ui,
                    m,
                    tr("Embeder texturas"),
                    tr(
                        "Copia dentro del .bsp las texturas que el mapa usa realmente (no el WAD \
                     entero, solo las que aparecen).\n\n\
                     QUÉ CAMBIA: el jugador ya no necesita tener el WAD. Se acabó el 'missing \
                     texture' al entrar al servidor y no hay que distribuir archivos aparte. \
                     A cambio el .bsp crece, típicamente entre unos cientos de KB y unos MB \
                     según cuántas texturas propias uses.\n\n\
                     Activado por defecto porque es lo que evita problemas a los jugadores. \
                     Desactívalo solo si distribuyes el WAD por tu cuenta y te importa el \
                     tamaño del .bsp.",
                    ),
                    Some(tr("recomendado")),
                    &mut self.opts.nowadtextures,
                );
                toggle_row(
                    ui,
                    m,
                    tr("Sin determinismo"),
                    tr(
                        "Por defecto este fork compila de forma reproducible: el mismo .map da \
                     siempre el mismo .bsp, byte por byte.\n\n\
                     QUÉ CAMBIA: activarlo devuelve el comportamiento original, donde dos \
                     compilaciones del mismo mapa pueden diferir en unos pocos clipnodes y \
                     marksurfaces, porque CSG numera los planos según qué hilo gana la \
                     carrera. Ahorra ~0.1% del tiempo total.\n\n\
                     El determinismo importa cuando persigues un bug: si el mapa sale con una \
                     grieta rara, conviene que vuelva a salir igual en la siguiente \
                     compilación en vez de desaparecer sola.",
                    ),
                    Some(tr("déjalo apagado")),
                    &mut self.opts.nodeterministic,
                );
                toggle_row(
                    ui,
                    m,
                    tr("Fusionar entidades estáticas"),
                    tr(
                        "Junta en una sola entidad las entidades brush que son intercambiables \
                     entre sí. Los brushes no se tocan: misma geometría, mismas texturas, \
                     misma iluminación, mismas colisiones. Lo único que cambia es de qué \
                     entidad cuelgan.\n\n\
                     QUÉ CAMBIA: cada entidad brush cuesta un modelo BSP, y esos modelos \
                     salen de la misma tabla de precache que comparten los modelos de \
                     jugadores, armas y sprites. Un campo de 200 arbustos hechos con \
                     func_illusionary pasa de gastar 200 slots a gastar unos pocos, uno por \
                     zona. Eso se paga por entidad, no por brush: un func_illusionary de 1 \
                     brush y otro de 80 cuestan lo mismo.\n\n\
                     PARA QUE TUS ARBUSTOS SE FUSIONEN, en el editor:\n\
                     · classname func_illusionary (o func_wall)\n\
                     · textura con '{' y rendermode Solid, renderamt 255\n\
                     · SIN targetname, sin target, sin brush de origin\n\
                     · todos con exactamente los mismos keyvalues\n\n\
                     NO tienes que agruparlos a mano en el editor. El compilador los agrupa \
                     por cercanía él solo, y a mano es más fácil colar en el grupo algo que \
                     tenga nombre.\n\n\
                     Basta con que UNA clave difiera (un renderamt distinto, zhlt_noclip \
                     puesto en unos sí y otros no) para que vayan a grupos separados. No es \
                     un error: es la garantía de que la fusión no cambia el comportamiento.\n\n\
                     Para dejar una entidad concreta fuera, ponle zhlt_nomerge 1.\n\n\
                     CÓMO SABER SI FUNCIONÓ: al terminar CSG el log dice 'Merged N static \
                     brush entities into M'. Si dice 0, o no aparece, es que algo las \
                     descalifica; activa 'Verbose' y el log lista cada grupo que sí armó.\n\n\
                     CUÁNDO NO USARLO: si tu mapa tiene pocas entidades brush no ganas nada. \
                     Esto es para mapas con mucha decoración repetida.\n\n\
                     Ver docs/MERGE_DE_ENTIDADES.md.",
                    ),
                    Some(tr("si usas mucha decoración")),
                    &mut self.opts.mergeentities,
                );
                if self.opts.mergeentities {
                    hint(
                        ui,
                        m,
                        tr(
                            "En el editor: func_illusionary + textura '{' + rendermode Solid + \
                         renderamt 255, sin targetname. Se agrupan solos, no los juntes a mano",
                        ),
                        OK,
                    );
                    row(
                        ui,
                        m,
                        tr("Tamaño de grupo"),
                        tr(
                            "Hasta cuántas unidades puede medir, en cualquier eje, la caja de un \
                         grupo fusionado. Es el único valor que quizá quieras tocar, y solo \
                         si sabes cómo es tu mapa.\n\n\
                         QUÉ CAMBIA: una entidad brush se descarta con el bounding box de su \
                         modelo: si la caja no está en el PVS del jugador, ni se manda ni se \
                         dibuja. Si se fusionara el mapa entero en una entidad, esa caja \
                         sería del tamaño del mapa y estaría en el PVS desde casi cualquier \
                         lado, así que se dibujaría decoración que no se ve. El límite \
                         mantiene cada grupo dentro de algo parecido a un sector.\n\n\
                         VALORES:\n\
                         · 512 — mapas de pasillos y habitaciones chicas, culling más fino\n\
                         · 1024 — el default, sirve para casi todo\n\
                         · 2048 — mapas abiertos, donde el PVS es malo igual y conviene \
                         ahorrar más slots\n\
                         · 0 — sin límite. No lo uses salvo que te estés quedando sin \
                         modelos y no te importe el rendimiento\n\n\
                         Si tras subirlo ves en r_speeds decoración dibujándose desde lejos, \
                         bájalo.",
                        ),
                        Some("1024"),
                        |ui| slider_u32(ui, m, &mut self.opts.mergesize, 0..=8192, 256.0),
                    );
                    if self.opts.mergesize == 0 {
                        hint(
                            ui,
                            m,
                            tr(
                                "Sin límite: la caja de un grupo puede abarcar el mapa entero y \
                             quedar siempre en el PVS. Ahorras modelos y pierdes culling",
                            ),
                            WARN,
                        );
                    } else if self.opts.mergesize >= 2048 {
                        hint(
                            ui,
                            m,
                            tr(
                                "Grupos grandes: solo para mapas abiertos. Mira r_speeds antes de \
                             dejarlo así",
                            ),
                            WARN,
                        );
                    }
                    toggle_row(
                        ui,
                        m,
                        tr("Fusionar también los modos mezclados"),
                        tr(
                            "Déjalo apagado salvo que sepas exactamente por qué lo enciendes.\n\n\
                         Por defecto solo se fusionan los render modes que el motor NO ordena \
                         por profundidad: Normal y Solid. Solid es el alpha test de las \
                         texturas '{' — el de la vegetación — y recorta el píxel en vez de \
                         mezclarlo, así que no hay nada que ordenar. Por eso el caso de los \
                         arbustos entra sin restricciones y no necesitas esta opción.\n\n\
                         QUÉ CAMBIA: suma los modos que sí se mezclan (Texture, Additive, \
                         Glow, Color). El motor los ordena usando un solo punto por entidad; \
                         si fusionas varias en una, todas pasan a compartir ese punto y se \
                         pueden dibujar en el orden equivocado entre ellas. Un cristal se ve \
                         delante de otro que en realidad está más cerca.\n\n\
                         Solo tiene sentido si tienes muchas entidades mezcladas juntas en \
                         una zona donde no se superponen visualmente entre sí. Y hay que \
                         verlo en el juego, porque el compilador no puede avisarte de esto.",
                        ),
                        Some(tr("déjalo apagado")),
                        &mut self.opts.mergeblend,
                    );
                    if self.opts.mergeblend {
                        hint(
                            ui,
                            m,
                            tr(
                                "Los cristales y efectos aditivos fusionados pueden dibujarse en \
                             el orden equivocado entre sí. Compruébalo en el juego",
                            ),
                            WARN,
                        );
                    }
                }
                toggle_row(
                    ui,
                    m,
                    tr("Informe de coste de texturas"),
                    tr(
                        "No cambia el .bsp. Solo añade un informe al final de CSG diciendo qué \
                     texturas lo están engordando.\n\n\
                     PARA QUÉ: si compilas con 'Meter las texturas en el BSP', el lump de \
                     texturas suele ser la mayor parte del archivo. Medido en mapas reales: \
                     82.8% y 69.9% del .bsp, contra 8.7% y 15.4% de la iluminación. El chart \
                     normal te da un único total y ahí se acaba; este te dice de qué está \
                     hecho.\n\n\
                     QUÉ MIRAR, la columna 'oversampled': cuántos píxeles tiene la textura \
                     por cada píxel que llega a mostrarse. Se calcula con la superficie real \
                     que pinta en el mapa y la escala de textura, no es una estimación.\n\
                     · 4x o más — le sobra resolución. Puedes bajarla a la mitad en cada eje \
                     y seguir teniendo un píxel por píxel en pantalla\n\
                     · alrededor de 1x — está usada a su resolución nativa, no la toques\n\
                     · por debajo de 1x — se repite sobre una superficie grande. Bajarla se \
                     va a notar\n\n\
                     Esa columna es el motivo de la opción. Mirando solo el tamaño parece que \
                     bajar todas las texturas de 256px ahorraría muchísimo, y en un mapa real \
                     medido resultó que no sobraba resolución en ninguna: eran texturas que \
                     se repiten sobre paredes enormes y bajarlas solo se habría visto peor.\n\n\
                     También avisa si dos texturas tienen los píxeles idénticos, que es peso \
                     pagado dos veces.\n\n\
                     CUÁNDO USARLO: cuando el .bsp pese más de lo que te gustaría. No hace \
                     falta dejarlo puesto en cada compilación.",
                    ),
                    Some(tr("cuando quieras adelgazar el mapa")),
                    &mut self.opts.texchart,
                );
                if self.opts.texchart {
                    hint(
                        ui,
                        m,
                        tr(
                            "Mira la columna 'oversampled': 4x o más significa que puedes bajar \
                         esa textura a la mitad sin que se note. Cerca de 1x, déjala",
                        ),
                        OK,
                    );
                }
                toggle_row(
                    ui,
                    m,
                    tr("Poner NULL en caras tapadas"),
                    tr(
                        "Quita las caras del mundo que un func_wall tapa por completo: el motor \
                     las dibuja y RAD las ilumina aunque nadie pueda verlas. Es lo que harías \
                     a mano con la textura NULL, sin tocar el editor.\n\n\
                     SOLO CUENTAN los func_wall que nunca cambian: sin targetname, con \
                     rendermode Normal, sin zhlt_invisible ni zhlt_noclip, y con todas sus \
                     caras en texturas opacas (nada de '{', agua ni texturas de herramienta). \
                     Un func_illusionary no cuenta: no es sólido y un jugador puede meterse \
                     adentro y ver lo que tapa.\n\n\
                     Una cara solo se quita si un brush del func_wall la cubre entera, con al \
                     menos 1 unidad de grosor delante. Si la tapa solo en parte, queda como \
                     está.\n\n\
                     CÓMO SABER CUÁNTAS QUITÓ: el log de CSG dice '-autonull: N world faces \
                     hidden by a func_wall set to NULL'. La pestaña Análisis lista las que \
                     quedan.\n\n\
                     CUÁNDO NO USARLO: si un plugin del servidor mueve, oculta o borra \
                     func_walls sin nombre, el hueco quedaría a la vista.",
                    ),
                    Some("-autonull"),
                    &mut self.opts.autonull,
                );
                row(
                    ui,
                    m,
                    tr("Extender el mundo"),
                    tr(
                        "Sube el límite de geometría más allá de +/-32768 unidades. Solo si tu \
                     mapa realmente excede el tamaño estándar; 0 deja el valor por defecto.",
                    ),
                    Some(tr("0 = normal")),
                    |ui| slider_u32(ui, m, &mut self.opts.worldextent, 0..=65536, 1024.0),
                );
            },
        );
        card(
            ui,
            tr("Brushes deformados"),
            tr("vertex manipulation de J.A.C.K. y Hammer"),
            |ui| {
                toggle_row(
                    ui,
                    m,
                    tr("Reconstruir brushes no planos"),
                    tr(
                        "Cuando mueves vértices en el editor, una cara puede dejar de ser plana: \
                     el editor la dibuja con sus vértices, pero el compilador solo guarda 3 \
                     puntos por cara y arma el plano con ellos. El sólido que compila no es \
                     el que ves, y en el juego aparecen caras invisibles, rendijas o caras \
                     con NULL.\n\n\
                     QUÉ CAMBIA: CSG detecta esos brushes y los rehace como el sólido convexo \
                     de sus vértices, que es lo que el editor muestra. No tienes que tocar \
                     nada en el editor. Las colisiones se siguen armando con los planos \
                     originales, así que no suben los clipnodes.\n\n\
                     Déjalo activado. Apagarlo solo sirve para comparar con el \
                     comportamiento de antes.",
                    ),
                    Some(tr("recomendado")),
                    &mut self.opts.convexfix,
                );
                if self.opts.convexfix {
                    row(
                        ui,
                        m,
                        tr("Diferencia mínima"),
                        tr(
                            "Cuántas unidades tiene que separarse el sólido del editor del sólido \
                         de los planos para que el brush se reconstruya.\n\n\
                         QUÉ CAMBIA: la mayoría de los brushes deformados difieren en unas \
                         centésimas, lo que no abre ninguna rendija visible. Reconstruirlos \
                         igual agrega caras: en ze_elysium, rehacer los 1081 candidatos subió \
                         un 17% las caras que ve cada hoja; con 0.2 se rehacen 48, cuesta un \
                         2% y las rendijas de zpa_house siguen cerradas.\n\n\
                         Bájalo solo si todavía ves una rendija fina en el juego.",
                        ),
                        Some("0.2"),
                        |ui| {
                            ui.spacing_mut().slider_width = (m.ctrl_w - 78.0).max(90.0);
                            ui.add(
                                egui::Slider::new(&mut self.opts.convexgap, 0.01..=2.0)
                                    .max_decimals(2),
                            );
                        },
                    );
                } else {
                    hint(
                        ui,
                        m,
                        tr("Los sólidos deformados pueden dejar caras invisibles o rendijas en el \
                         juego"),
                        WARN,
                    );
                }
            },
        );
        self.ui_extra(ui, "CSG");
    }

    fn ui_bsp(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        card(
            ui,
            "BSP",
            tr("construye el árbol, fusiona coplanares y subdivide caras"),
            |ui| {
                row(
                    ui,
                    m,
                    "Subdivide",
                    tr(
                        "Tamaño máximo de una cara antes de partirla. 240 NO es un número \
                     conservador: es el techo que impone MAX_SURFACE_EXTENT. Si lo subes, el \
                     mapa deja de cargar en el software renderer y en el HLDS. Bajarlo genera \
                     más caras y baja los FPS. Déjalo en 240.",
                    ),
                    Some(tr("240, no tocar")),
                    |ui| slider_u32(ui, m, &mut self.opts.subdivide, 64..=512, 0.0),
                );
                row(
                    ui,
                    m,
                    "Max node size",
                    tr("Tamaño máximo, en unidades, de un nodo del árbol BSP antes de partirlo.\n\n\
                     QUÉ CAMBIA: más chico produce más nodos y hojas, lo que da un PVS más \
                     fino (VIS puede descartar mejor) pero también más caras, un BSP más \
                     grande y VIS más lento. Más grande hace lo contrario: compila antes y el \
                     PVS queda más grueso.\n\n\
                     1024 es el equilibrio probado. Bajarlo a 512 a veces ayuda en mapas muy \
                     abiertos, pero mídelo con r_speeds antes de darlo por bueno: es igual de \
                     fácil empeorar los FPS."),
                    Some("1024"),
                    |ui| slider_u32(ui, m, &mut self.opts.maxnodesize, 64..=4096, 0.0),
                );
                toggle_row(
                    ui,
                    m,
                    tr("Optimizar atlas de luz"),
                    tr(
                        "Activa -lmoptimize. Reordena las caras para desperdiciar menos espacio \
                     en las páginas de lightmap. Puede reducir páginas ocupadas sin cambiar \
                     la geometría ni la calidad de iluminación.",
                    ),
                    Some("-lmoptimize"),
                    &mut self.opts.lmoptimize,
                );
                toggle_row(
                    ui,
                    m,
                    tr("Subdividir por celdas de luz"),
                    tr(
                        "Activa -gridsubdivide. El motor acepta una cara mientras toque 16 celdas \
                     de lightmap o menos. La regla clásica no cuenta celdas: corta cada 224 \
                     unidades y deja pasar hasta 240, así que una pared de 256 alineada a la \
                     grilla sale partida en 224 + 32.\n\n\
                     Con esta opción BSP cuenta las celdas igual que el motor y corta solo \
                     cuando la cara pasa de 16. Los mapas de prueba quedaron con entre 3 % y \
                     20 % menos caras, sin cambiar la geometría ni la iluminación: menos wpoly \
                     y RAD un poco más rápido.\n\n\
                     BSP vuelve a contar al soldar los vértices y antes de escribir el archivo; \
                     si una cara no cabe, la compilación se detiene con un error en vez de \
                     dejar un mapa que no carga. Ignora el valor de Subdivide. Prueba el mapa \
                     en el juego antes de publicarlo.",
                    ),
                    Some(tr("-gridsubdivide, menos caras")),
                    &mut self.opts.gridsubdivide,
                );
            },
        );

        card(
            ui,
            tr("Atajos de prueba"),
            tr("no los uses para un compilado final"),
            |ui| {
                toggle_row(
                    ui,
                    m,
                    tr("Solo buscar leaks"),
                    tr("Corta BSP en cuanto termina de buscar leaks. Sirve para saber en segundos \
                 si el mapa está sellado, pero no produce un mapa jugable."),
                    None,
                    &mut self.opts.leakonly,
                );
                toggle_row(
                    ui,
                    m,
                    tr("Encontrar todos los leaks"),
                    tr("Activa -allleaks. Si el mapa está abierto, BSP continúa el relevamiento y \
                 marca todos los agujeros que encuentre en vez de detenerse en el primero. \
                 Útil para corregir varias fugas en una sola pasada."),
                    None,
                    &mut self.opts.allleaks,
                );
                toggle_row(
                    ui,
                    m,
                    tr("Sin t-junctions"),
                    tr(
                        "Saltea el arreglo de t-junctions. Más rápido, pero vas a ver grietas de \
                 luz entre caras. Solo para pruebas.",
                    ),
                    None,
                    &mut self.opts.notjunc,
                );
                toggle_row(
                    ui,
                    m,
                    tr("Sin clipping hull"),
                    tr(
                        "No genera la geometría de colisión. El mapa carga pero el jugador \
                 atraviesa las paredes. Solo para mirar geometría.",
                    ),
                    None,
                    &mut self.opts.noclip,
                );
            },
        );

        self.ui_extra(ui, "BSP");
    }

    fn ui_vis(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        card(
            ui,
            "VIS",
            tr("calcula qué se ve desde dónde: define los FPS del mapa"),
            |ui| {
                row(
                    ui,
                    m,
                    tr("Calidad"),
                    tr(
                        "El PVS que calcula VIS decide cuánto le pide el mapa al motor en cada \
                     frame. Cuanto más ajustado, menos wpoly y más FPS.",
                    ),
                    Some(tr("full para publicar")),
                    |ui| {
                        egui::ComboBox::from_id_source("vis_q")
                            .width(m.ctrl_w)
                            .selected_text(self.opts.vis_quality.label())
                            .show_ui(ui, |ui| {
                                for q in [VisQuality::Fast, VisQuality::Normal, VisQuality::Full] {
                                    ui.selectable_value(&mut self.opts.vis_quality, q, q.label())
                                        .on_hover_text(q.help());
                                }
                            });
                    },
                );
                ui.add_space(2.0);
                ui.label(
                    RichText::new(self.opts.vis_quality.help())
                        .color(MUTED)
                        .small(),
                );
                ui.add_space(6.0);
                row(
                    ui,
                    m,
                    tr("Distancia máxima"),
                    tr(
                        "Recorta la visibilidad más allá de N unidades. Puede ayudar en mapas \
                     enormes y abiertos, pero mal usado produce geometría que aparece de \
                     golpe. 0 lo desactiva.",
                    ),
                    Some(tr("0 = sin límite")),
                    |ui| slider_u32(ui, m, &mut self.opts.maxdistance, 0..=8192, 64.0),
                );
            },
        );
        self.ui_extra(ui, "VIS");
    }

    fn ui_rad(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        card(
            ui,
            "RAD",
            tr("la iluminación: ~95% del tiempo de compilación"),
            |ui| {
                ui.label(
                    RichText::new(tr(
                        "RAD no cambia la geometría que dibuja el motor: subir la calidad \
                         de luz cuesta tiempo de compilación, no FPS en juego.",
                    ))
                    .color(OK)
                    .small(),
                );
                ui.add_space(8.0);

                row(
                    ui,
                    m,
                    tr("Nivel de cielo"),
                    tr(
                        "Cuántos rayos lanza cada muestra hacia el cielo: nivel 4 = 258 rayos, \
                     5 = 1026, 6 = 4098, 7 = 16386. Medido, este loop es el 96% de todos los \
                     rayos de RAD. El nivel 6 usa 4x menos rayos que el 7 con una diferencia \
                     máxima de 1/255 por luxel, o sea invisible. Por eso el default de este \
                     fork es 6 y no 7.",
                    ),
                    Some("6"),
                    |ui| slider_u32(ui, m, &mut self.opts.skylevel, 4..=8, 0.0),
                );
                toggle_row(
                    ui,
                    m,
                    tr("Cielo suave"),
                    tr(
                        "Ilumina cada punto con todo el domo del cielo en lugar de una sola \
                     dirección.\n\n\
                     QUÉ CAMBIA: con esto los bordes de sombra en exteriores son graduales, \
                     como en la realidad, y las zonas en sombra reciben algo de luz azulada \
                     del cielo. Sin esto el sol es una sola dirección y las sombras quedan \
                     duras y de borde nítido, con aspecto de mapa antiguo.\n\n\
                     Apagarlo fuerza el nivel de cielo a 4 (258 rayos) y acelera bastante, \
                     pero la diferencia visual en exteriores es evidente.",
                    ),
                    Some(tr("recomendado")),
                    &mut self.opts.softsky,
                );
                toggle_row(
                    ui,
                    m,
                    "Oversampling (-extra)",
                    tr(
                        "Toma 9 muestras de luz por cada luxel en vez de 1, y promedia.\n\n\
                     QUÉ CAMBIA: es la mejora de calidad más visible de RAD. Sin esto los \
                     bordes de sombra salen escalonados, con el típico dentado de lightmap de \
                     16 unidades; con esto quedan suaves. También desaparecen los puntos de \
                     luz mal calculados en esquinas y superficies inclinadas.\n\n\
                     Cuesta tiempo de compilación y CERO FPS en juego: el lightmap resultante \
                     tiene exactamente el mismo tamaño.",
                    ),
                    Some(tr("recomendado")),
                    &mut self.opts.extra_sampling,
                );
                row(
                    ui,
                    m,
                    "Bounces",
                    tr("Cuántas veces se le permite rebotar a la luz antes de darla por agotada.\n\n\
                     QUÉ CAMBIA: con 0 solo hay luz directa, así que todo lo que no ve una \
                     lámpara queda negro. Cada rebote reparte luz desde las superficies \
                     iluminadas hacia las que no lo están, y además les tiñe el color: un piso \
                     rojo iluminado va a teñir de rojo la pared de al lado. Los primeros \
                     rebotes cambian mucho; a partir de ~12 el aporte es tan pequeño que \
                     prácticamente no se distingue.\n\n\
                     Cuesta tiempo, no FPS. 12 es lo que aplica -extra en este fork."),
                    Some("12"),
                    |ui| slider_u32(ui, m, &mut self.opts.bounce, 0..=32, 0.0),
                );
                toggle_row(
                    ui,
                    m,
                    tr("RAD rápido"),
                    tr("Modo borrador de la iluminación.\n\n\
                     QUÉ CAMBIA: baja la calidad del muestreo y simplifica el cálculo de \
                     rebotes. El resultado sirve para ver que las luces están donde \
                     corresponde y que no quedó nada a oscuras, pero los degradados salen \
                     sucios y las sombras imprecisas.\n\n\
                     Útil mientras construyes; nunca para la versión que publicas."),
                    None,
                    &mut self.opts.rad_fast,
                );
            },
        );

        card(ui, tr("Detalle y suavizado"), "", |ui| {
            row(
                ui,
                m,
                "Chop",
                tr(
                    "Tamaño, en unidades, de los parches en que RAD divide las superficies \
                 para repartir la luz rebotada.\n\n\
                 QUÉ CAMBIA: cada parche emite y recibe luz como una unidad. Más chico da \
                 luz indirecta con más detalle (los degradados en paredes grandes dejan de \
                 verse por bloques), pero el coste crece rápido: el trabajo va con el \
                 cuadrado de la cantidad de parches, así que bajarlo a la mitad puede \
                 cuadruplicar el tiempo y la RAM.\n\n\
                 64 es el default. Si un muro grande se ve 'por manchones', prueba 48 o 32 \
                 antes de tocar nada más.",
                ),
                Some("64"),
                |ui| slider_f32(ui, m, &mut self.opts.chop, 16.0..=128.0),
            );
            row(
                ui,
                m,
                "Texchop",
                tr(
                    "Lo mismo que chop, pero para las superficies que EMITEN luz: las \
                 texlights definidas en lights.rad.\n\n\
                 QUÉ CAMBIA: controla con cuánto detalle se reparte la luz que sale de un \
                 cartel luminoso o un tubo fluorescente. Más chico hace que la forma de la \
                 fuente se note en la luz que proyecta, en vez de comportarse como una \
                 mancha difusa.\n\n\
                 Es más bajo que chop (32 contra 64) porque las texlights suelen ser \
                 pequeñas y su forma sí importa.",
                ),
                Some("32"),
                |ui| slider_f32(ui, m, &mut self.opts.texchop, 8.0..=128.0),
            );
            row(
                ui,
                m,
                "Smooth",
                tr(
                    "Ángulo máximo, en grados, para que dos caras vecinas se iluminen como si \
                 fueran una superficie curva continua.\n\n\
                 QUÉ CAMBIA: si el ángulo entre dos caras es menor que este valor, RAD \
                 mezcla sus normales y la luz cruza de una a otra sin corte. Por encima, \
                 deja un borde marcado.\n\n\
                 Subirlo suaviza terreno y arcos hechos con muchas caras. Pasarse hace que \
                 esquinas que deberían tener una arista clara se vean redondeadas y \
                 blandas. 50 grados funciona para casi todo; 70 para terreno muy \
                 facetado.",
                ),
                Some("50"),
                |ui| slider_f32(ui, m, &mut self.opts.smooth, 0.0..=180.0),
            );
        });

        self.ui_rad_shading(ui, m);
        self.ui_rad_grading(ui, m);

        card(
            ui,
            tr("Aceleración GPU"),
            tr("Activado con selección automática elige CPU o GPU según el mapa (recomendado)."),
            |ui| {
                toggle_row(
                    ui,
                    m,
                    tr("Aceleración GPU"),
                    tr(
                        "La selección automática elige según las luces, las sombras suaves y la oclusión ambiental del mapa. Vulkan admite PCF y oclusión sobre toda la luz (-aoall). La oclusión solo de luz directa (-ao) requiere CPU. Si Vulkan no está disponible, RAD usa la CPU. El redondeo puede cambiar algunos valores de iluminación. Desactiva la GPU para comparar con la referencia de CPU.",
                    ),
                    Some(tr("recomendado")),
                    &mut self.opts.gpu,
                );
                if self.opts.gpu {
                    toggle_row(
                        ui,
                        m,
                        tr("Selección automática"),
                        tr(
                            "Elige automáticamente entre CPU y GPU en cada fase según la carga \
                         del mapa (recomendado). Desactívalo solo si quieres forzar siempre GPU \
                         (-gpu) incluso en mapas pequeños.",
                        ),
                        Some(tr("recomendado")),
                        &mut self.opts.gpu_auto,
                    );
                    toggle_row(
                        ui,
                        m,
                        tr("Gather directo"),
                        tr(
                            "Permite que Vulkan calcule las luces directas compatibles. Entidades o \
                         modelos no soportados vuelven a CPU sin cambiar el resultado.",
                        ),
                        Some("-gpu-gather"),
                        &mut self.opts.gpu_gather,
                    );
                    toggle_row(
                        ui,
                        m,
                        tr("Transferencias Sparse"),
                        tr("Permite que Vulkan calcule los factores entre parches de la matriz Sparse. \
                         Los rebotes consumen luego esos mismos factores con la ruta de referencia."),
                        Some("-gpu-transfers"),
                        &mut self.opts.gpu_transfers,
                    );
                    if self.opts.gpu_gather || self.opts.gpu_transfers {
                        row(
                            ui,
                            m,
                            tr("Tiempo activo de GPU"),
                            tr("RAD añade pausas entre lotes de Vulkan para acercarse al \
                                porcentaje de tiempo activo elegido. Con 100 % se eliminan las pausas."),
                            Some("-gpuduty"),
                            |ui| {
                                ui.spacing_mut().slider_width = (m.ctrl_w - 78.0).max(90.0);
                                ui.add(egui::Slider::new(&mut self.opts.gpu_duty, 1..=100).suffix(" %"));
                            },
                        );
                        if self.opts.gpu_duty < 100 {
                            hint(
                                ui,
                                m,
                                tr("El objetivo es un promedio. La carga instantánea puede ser mayor."),
                                MUTED,
                            );
                        }
                    }
                    row(
                        ui,
                        m,
                        tr("Adaptador GPU"),
                        tr("Índice del dispositivo Vulkan que RAD debe usar. -1 elige \
                         automáticamente; usa un número solo si tienes varias GPU y sabes el \
                         índice que imprime RAD."),
                        Some(tr("-1 = automático")),
                        |ui| {
                            ui.spacing_mut().slider_width = (m.ctrl_w - 78.0).max(90.0);
                            ui.add(egui::Slider::new(&mut self.opts.gpu_adapter, -1..=15));
                        },
                    );
                }
            },
        );

        card(ui, tr("Avanzado"), "", |ui| {
            row(
                ui,
                m,
                "Vismatrix",
                tr(
                    "Cómo guarda RAD la visibilidad entre parches. Es una decisión de \
                 memoria y velocidad, no de calidad: las cuatro dan la misma luz.",
                ),
                Some(tr("automático")),
                |ui| {
                    egui::ComboBox::from_id_source("vismat")
                        .width(m.ctrl_w)
                        .selected_text(self.opts.vismatrix.label())
                        .show_ui(ui, |ui| {
                            for mm in [
                                VisMatrix::Auto,
                                VisMatrix::Normal,
                                VisMatrix::Sparse,
                                VisMatrix::Off,
                            ] {
                                ui.selectable_value(&mut self.opts.vismatrix, mm, mm.label())
                                    .on_hover_text(mm.help());
                            }
                        });
                },
            );
            toggle_row(
                ui,
                m,
                tr("Motor pre-25 aniv."),
                tr("Baja el umbral de recorte de luz de 255 a 188.\n\n\
                 QUÉ CAMBIA: limita antes las zonas muy brillantes para conservar el \
                 comportamiento esperado por motores anteriores al aniversario 25. Viene \
                 activado para mantener el default histórico de ReSDHLT.\n\n\
                 No todos los clientes y forks renderizan el límite igual. Antes de \
                 publicar, compara una zona brillante con el cliente y servidor reales de \
                 tu comunidad; desactívalo si tu objetivo confirmado es el motor nuevo."),
                Some(tr("compatibilidad")),
                &mut self.opts.pre25,
            );
            toggle_row(
                ui,
                m,
                tr("Ignorar sombras de modelos"),
                tr(
                    "Hace que RAD ignore la clave zhlt_studioshadow de las entidades.\n\n\
                 QUÉ CAMBIA: esa clave permite que un modelo (un árbol, una reja, una \
                 estatua) proyecte sombra real sobre el mapa, trazando su malla \
                 triángulo a triángulo. Con esta opción los modelos dejan de proyectar \
                 sombra: la luz los atraviesa como si no existieran.\n\n\
                 Solo importa si tu mapa usa esa clave. Cuando la usa, trazar la malla es \
                 caro, así que activarlo acelera bastante los compilados de prueba. Para \
                 la versión final déjalo apagado.",
                ),
                None,
                &mut self.opts.nostudioshadow,
            );
            toggle_row(
                ui,
                m,
                tr("Sombras de todos los modelos"),
                tr(
                    "Hace que todo modelo .mdl puesto como entidad (cycler_sprite y \
                 similares) proyecte sombra, sin poner zhlt_studioshadow en cada uno.\n\n\
                 QUÉ CAMBIA: árboles, cajas y estatuas oscurecen el piso y las paredes \
                 como un sólido. Quedan afuera los modelos transparentes o aditivos \
                 (rendermode), y uno puntual se excluye con zhlt_studioshadow 0.\n\n\
                 Los .mdl se buscan en la carpeta del juego, un nivel arriba de maps\\. \
                 Trazar las mallas es caro: con muchos modelos, el compilado tarda más.",
                ),
                None,
                &mut self.opts.studioshadowall,
            );
            toggle_row(
                ui,
                m,
                tr("Dejar que el modelo tape su luz"),
                tr("Desactiva la protección del texel con el que el juego ilumina cada modelo.\n\n\
                 QUÉ CAMBIA: el juego ilumina un modelo entero con un solo texel del \
                 lightmap, el que tiene debajo. Si el modelo da sombra sobre ese texel, \
                 se ve negro. Por defecto RAD deja ese texel sin la sombra del propio \
                 modelo: el modelo recibe la luz del lugar y queda una mancha algo más \
                 clara justo debajo (unos 5x5 texels, 3x3 con -extra).\n\n\
                 Actívalo solo si esa mancha se nota más que el modelo oscuro."),
                None,
                &mut self.opts.nostudiolightspot,
            );
            toggle_row(
                ui,
                m,
                tr("Caché incremental"),
                tr("Reutiliza geometría BSP, visibilidad, transferencias de luz y oclusión compatible entre compilaciones. Guarda cachés descartables junto al mapa. Desactívala para recalcular todo."),
                None,
                &mut self.opts.incremental,
            );
            toggle_row(
                ui,
                m,
                tr("Perfilar RAD"),
                tr(
                    "Imprime al final en qué gasta RAD el tiempo, con conteos de llamadas. \
                 Sirve para entender un compilado lento, no para uso normal.",
                ),
                None,
                &mut self.opts.profile,
            );
        });

        card(
            ui,
            tr("Aceleración opcional"),
            tr("Las opciones aproximadas pueden cambiar la iluminación. Compara el resultado antes de publicar."),
            |ui| {
                let face_cache = self.opts.can_cache_faces();
                let light_cache = self.opts.can_cache_lights();
                ui.add_enabled_ui(face_cache, |ui| {
                    toggle_row(ui, m, tr("Caché de caras"),
                        tr("Reutiliza la iluminación directa de caras y parches aunque cambies la gamma, la escala o los rebotes. Al editar luces puntuales o focos compatibles, omite las caras sin cambios. Funciona en CPU y Vulkan con un solo estilo de luz y muestreo fijo."),
                        Some("-facecache"), &mut self.opts.face_cache);
                });
                ui.add_enabled_ui(light_cache, |ui| {
                    toggle_row(ui, m, tr("Caché de luces"),
                        tr("Reutiliza iluminación directa al editar luces puntuales o focos en mapas con un solo estilo de luz. RAD comprueba si los datos siguen siendo válidos. Requiere que la iluminación directa se ejecute en Vulkan."),
                        Some("-lightcache"), &mut self.opts.light_cache);
                });
                if !face_cache {
                    hint(ui, m, tr("Activa Caché incremental. Usa oclusión global o desactívala."), MUTED);
                } else if !light_cache {
                    hint(ui, m, tr("La caché de luces requiere GPU y Gather directo."), MUTED);
                }
                let shadows = self.opts.can_adapt_shadows();
                ui.add_enabled_ui(shadows, |ui| {
                    toggle_row(ui, m, tr("Sombras adaptativas"),
                        tr("Reduce las muestras en contribuciones débiles de luz y ajusta el muestreo del cielo difuso. Comprueba las sombras finas y las aberturas pequeñas."),
                        Some(tr("aprox.")), &mut self.opts.adaptive_shadows);
                });
                if !shadows {
                    hint(ui, m, tr("Usa PCF 2 o superior. El filtrado adaptativo del cielo también requiere cielo suave de nivel 5 o superior."), MUTED);
                }
                let bounce = self.opts.can_bounce_on_gpu();
                ui.add_enabled_ui(bounce, |ui| {
                    toggle_row(ui, m, tr("Rebotes GPU"),
                        tr("Calcula varios rebotes en Vulkan cuando el mapa es compatible. La precisión de la GPU puede modificar el redondeo de los colores."),
                        Some(tr("aprox.")), &mut self.opts.gpu_bounces);
                });
                if !bounce {
                    hint(ui, m, tr("Activa GPU y Transferencias Sparse y elige al menos dos rebotes."), MUTED);
                }
                ui.add_enabled_ui(self.opts.bounce >= 2, |ui| {
                    toggle_row(ui, m, tr("Convergencia"),
                        tr("Detiene los rebotes cuando la variación máxima de luz por canal en los parches llega a 0,01 o menos. Solo se aplica en rutas compatibles con dos o más rebotes."),
                        Some(tr("aprox.")), &mut self.opts.early_convergence);
                });
            },
        );

        self.ui_extra(ui, "RAD");
    }

    fn ui_rad_grading(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        let grade = &mut self.opts.grading;
        card(
            ui,
            tr("Corrección de color"),
            tr("se aplica a los lightmaps finales"),
            |ui| {
                row(
                    ui,
                    m,
                    tr("Contraste"),
                    tr("Aumenta o reduce la diferencia entre luces y sombras."),
                    Some("1"),
                    |ui| slider_f32(ui, m, &mut grade.contrast, 0.0..=4.0),
                );
                row(
                    ui,
                    m,
                    tr("Saturación"),
                    tr("Con 0 la iluminación queda en escala de grises."),
                    Some("1"),
                    |ui| slider_f32(ui, m, &mut grade.saturation, 0.0..=4.0),
                );
                row(
                    ui,
                    m,
                    tr("Exposición (EV)"),
                    tr("Cada EV adicional duplica la intensidad."),
                    Some("0"),
                    |ui| slider_f32(ui, m, &mut grade.exposure, -10.0..=10.0),
                );
                row(
                    ui,
                    m,
                    tr("Temperatura"),
                    tr("Usa valores negativos para tonos fríos y positivos para tonos cálidos."),
                    Some("0"),
                    |ui| slider_f32(ui, m, &mut grade.temperature, -1.0..=1.0),
                );
                row(
                    ui,
                    m,
                    tr("Intensidad selectiva"),
                    tr("Ajusta sobre todo los colores poco saturados."),
                    Some("0"),
                    |ui| slider_f32(ui, m, &mut grade.vibrance, -1.0..=1.0),
                );
                row(
                    ui,
                    m,
                    tr("LUT 3D"),
                    tr("Selecciona una tabla de color .cube o deja el campo vacío."),
                    None,
                    |ui| {
                        let path = grade.lut.trim();
                        let state = (!path.is_empty()).then(|| Path::new(path).is_file());
                        path_row(
                            ui,
                            m,
                            &mut grade.lut,
                            state,
                            tr("Buscar"),
                            || pick_file(tr("LUT 3D"), "cube"),
                            true,
                        );
                    },
                );
            },
        );
    }

    fn ui_rad_shading(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        card(
            ui,
            tr("Sombras y oclusión"),
            tr("todo apagado por defecto; sin tocarlo el mapa sale igual"),
            |ui| {
                row(
                    ui,
                    m,
                    tr("Oclusión ambiental"),
                    tr(
                        "Oscurece la luz en rincones, bajo repisas y junto a objetos, donde en la \
                     realidad llega menos luz de alrededor. Cada muestra de luz lanza rayos \
                     en media esfera y se oscurece según cuántos chocan con geometría cerca.\n\n\
                     QUÉ MODO USAR: si tu mapa se ilumina con light, light_spot y \
                     light_environment, 'solo luz directa'. Si se ilumina con texlights, \
                     'toda la luz': el otro modo no toca la luz de las texlights y casi no se \
                     notaría.\n\n\
                     Cuesta tiempo de compilación y cero FPS.",
                    ),
                    Some(tr("apagada")),
                    |ui| {
                        egui::ComboBox::from_id_source("ao_mode")
                            .width(m.ctrl_w)
                            .selected_text(self.opts.ao.label())
                            .show_ui(ui, |ui| {
                                for mode in [AoMode::Off, AoMode::Direct, AoMode::All] {
                                    ui.selectable_value(&mut self.opts.ao, mode, mode.label())
                                        .on_hover_text(mode.help());
                                }
                            });
                    },
                );
                if self.opts.ao != AoMode::Off {
                    hint(ui, m, self.opts.ao.help(), MUTED);
                    row(
                        ui,
                        m,
                        tr("Alcance"),
                        tr(
                            "Hasta cuántas unidades busca geometría cada rayo. Más alcance \
                         oscurece zonas más amplias alrededor de cada objeto; poco alcance \
                         marca solo las esquinas.",
                        ),
                        Some("32"),
                        |ui| slider_f32(ui, m, &mut self.opts.ao_scale, 1.0..=1024.0),
                    );
                    row(
                        ui,
                        m,
                        tr("Intensidad"),
                        tr(
                            "Cuánto oscurece la oclusión: 1 es el efecto completo, 0 no hace \
                         nada. Bájalo si los rincones quedan demasiado negros.",
                        ),
                        Some("1"),
                        |ui| slider_f32(ui, m, &mut self.opts.ao_opacity, 0.0..=1.0),
                    );
                    row(
                        ui,
                        m,
                        tr("Caída"),
                        tr(
                            "Cómo pesa la distancia del choque. 1 es lineal. Más alto deja \
                         solo el oscurecido pegado a la geometría; más bajo lo extiende.",
                        ),
                        Some("1"),
                        |ui| slider_f32(ui, m, &mut self.opts.ao_gain, 0.125..=8.0),
                    );
                    row(
                        ui,
                        m,
                        tr("Rayos por muestra"),
                        tr(
                            "1 = 6 rayos, 2 = 18, 3 = 66, 4 = 258. Más rayos dan una oclusión \
                         más suave y cuestan más tiempo. 3 alcanza para casi todo.",
                        ),
                        Some("3"),
                        |ui| slider_u32(ui, m, &mut self.opts.ao_level, 1..=6, 0.0),
                    );
                    row(
                        ui,
                        m,
                        tr("Descartar rayos débiles"),
                        tr(
                            "Salta los rayos que casi no aportan (los muy rasantes). Ahorra \
                         tiempo sin cambio visible. 0 los traza todos.",
                        ),
                        Some("0.045"),
                        |ui| {
                            ui.spacing_mut().slider_width = (m.ctrl_w - 78.0).max(90.0);
                            ui.add(
                                egui::Slider::new(&mut self.opts.ao_minweight, 0.0..=0.1)
                                    .max_decimals(3),
                            );
                        },
                    );
                    row(
                        ui,
                        m,
                        tr("Color"),
                        tr(
                            "Hacia qué color tiñe la oclusión. Negro es lo normal; un tono \
                         oscuro frío o cálido puede darle carácter a un mapa.",
                        ),
                        Some(tr("negro")),
                        |ui| {
                            egui::color_picker::color_edit_button_srgb(ui, &mut self.opts.ao_color);
                            let [r, g, b] = self.opts.ao_color;
                            ui.label(RichText::new(format!("{r} {g} {b}")).color(MUTED).small());
                        },
                    );
                }

                row(
                    ui,
                    m,
                    tr("Sombras suaves"),
                    tr(
                        "Cuántos rayos de sombra por eje traza cada muestra hacia cada luz: 1 es \
                     un rayo (sombra dura, lo de siempre), 3 son 9 rayos repartidos en el \
                     tamaño de un texel de lightmap.\n\n\
                     QUÉ CAMBIA: el borde de las sombras pasa de una escalera de texels a un \
                     degradado corto. Afecta a light, light_spot y light_environment; las \
                     texlights ya dan sombras blandas.\n\n\
                     El coste crece con el cuadrado del valor. RAD usa Vulkan cuando la configuración es compatible.",
                    ),
                    Some(tr("1 = apagado")),
                    |ui| slider_u32(ui, m, &mut self.opts.pcf, 1..=8, 0.0),
                );
                if self.opts.pcf > 1 {
                    hint(
                        ui,
                        m,
                        &tf!(
                            "{rays} rayos de sombra por muestra y luz. 3 es el valor útil; más \
                             casi no se distingue y cuesta más",
                            rays = self.opts.pcf * self.opts.pcf
                        ),
                        OK,
                    );
                }
                row(
                    ui,
                    m,
                    tr("Frenar la luz que se filtra"),
                    tr(
                        "RAD suaviza cada luxel promediándolo con sus vecinos. En el borde de \
                     una sombra fina o al pie de una pared, esos vecinos iluminados meten luz \
                     donde no debería haber.\n\n\
                     QUÉ CAMBIA: un vecino más brillante que el luxel pesa menos en el \
                     promedio, hasta 1 - N de su peso. 0 lo apaga, 0.5 es un buen punto de \
                     partida, 1 no deja entrar a ningún vecino más brillante.\n\n\
                     Actúa sobre la luz directa de light, light_spot y light_environment. \
                     Un mapa iluminado casi solo con texlights no cambia.",
                    ),
                    Some(tr("0 = apagado")),
                    |ui| slider_f32(ui, m, &mut self.opts.blurclamp, 0.0..=1.0),
                );
            },
        );
    }

    fn ui_analysis(&mut self, ui: &mut egui::Ui, m: &Metrics) {
        let running = self.analysis_job.is_some();
        let prefs_before = self.lib.analysis.clone();
        card(
            ui,
            tr("Analizar el mapa compilado"),
            tr("busca agujeros, zonas caras en FPS y caras que se dibujan de más"),
            |ui| {
                let target = self.analysis_target();
                row(
                    ui,
                    m,
                    tr("Archivo .bsp"),
                    tr(
                        "Vacío analiza el .bsp que dejó la última compilación de este proyecto. \
                     Elige otro para revisar cualquier mapa, aunque no lo hayas compilado tú.",
                    ),
                    None,
                    |ui| {
                        let state = target.as_ref().map(|p| p.is_file());
                        path_row(
                            ui,
                            m,
                            &mut self.analysis_bsp,
                            state,
                            tr("Buscar"),
                            || pick_file(tr("Mapa compilado"), "bsp"),
                            true,
                        );
                    },
                );
                if self.analysis_bsp.trim().is_empty() {
                    let text = match &target {
                        Some(p) => tf!("Último compilado: {path}", path = p.display()),
                        None => {
                            tr("Todavía no hay un .bsp compilado para este proyecto").to_string()
                        }
                    };
                    hint(ui, m, &text, MUTED);
                }

                let prefs = &mut self.lib.analysis;
                toggle_row(
                    ui,
                    m,
                    tr("Agujeros"),
                    tr("Lanza rayos por el mapa compilado. Donde uno entra en una pared y ninguna \
                     cara dibujada lo tapa, el jugador vería a través: es el problema de las \
                     caras invisibles de los brushes deformados.\n\n\
                     Si el .map del proyecto es el de este .bsp, los rayos apuntan a cada cara \
                     visible del .map, así que no se escapa ninguna."),
                    Some(tr("recomendado")),
                    &mut prefs.holes,
                );
                if prefs.holes {
                    row(
                        ui,
                        m,
                        tr("Rayos"),
                        tr(
                            "Más rayos revisan más superficie y tardan más. 20000 alcanza para \
                         un mapa normal; súbelo en mapas enormes.",
                        ),
                        Some("20000"),
                        |ui| slider_u32(ui, m, &mut prefs.rays, 1000..=200000, 1000.0),
                    );
                }
                toggle_row(
                    ui,
                    m,
                    tr("wpoly por zona"),
                    tr(
                        "Cuenta, para cada hoja del mapa, cuántas caras del mundo le manda el PVS \
                     al motor. Eso es lo que sigue el wpoly y lo que baja los FPS. Lista las \
                     zonas peores para que sepas dónde poner HINT o cortar una visual.",
                    ),
                    Some("FPS"),
                    &mut prefs.wpoly,
                );
                if prefs.wpoly {
                    row(
                        ui,
                        m,
                        tr("Radio de zona"),
                        tr("Hojas más cerca que esto se juntan en una sola zona de la lista."),
                        Some("256"),
                        |ui| slider_f32(ui, m, &mut prefs.radius, 64.0..=2048.0),
                    );
                }
                toggle_row(
                    ui,
                    m,
                    tr("Caras ocultas"),
                    tr(
                        "Caras que se dibujan y se iluminan sin que nadie pueda verlas: paredes \
                     del mundo tapadas del todo por un func_wall fijo, y caras de entidades \
                     metidas dentro de paredes. Con NULL o func_detail se van.\n\n\
                     Un func_illusionary no cuenta: no es sólido, y un jugador puede meterse \
                     en un arbusto y ver el piso de abajo.",
                    ),
                    Some("FPS"),
                    &mut prefs.hidden,
                );
                toggle_row(
                    ui,
                    m,
                    tr("Geometría"),
                    tr(
                        "Revisa que cada cara sea plana, convexa y sin vértices repetidos, y \
                     cuenta los pares de caras que todavía se podrían fusionar. Un error aquí \
                     es del compilador, no tuyo.",
                    ),
                    None,
                    &mut prefs.geometry,
                );
                toggle_row(
                    ui,
                    m,
                    tr("Analizar al compilar"),
                    tr(
                        "Corre el análisis solo cada vez que una compilación termina bien. Tarda \
                     unos segundos y avisa en esta pestaña.",
                    ),
                    Some(tr("recomendado")),
                    &mut prefs.after_compile,
                );

                let any = prefs.holes || prefs.wpoly || prefs.hidden || prefs.geometry;
                ui.add_space(6.0);
                ui.horizontal(|ui| {
                    if running {
                        if ui.button(tr("Cancelar")).clicked() {
                            if let Some(job) = &self.analysis_job {
                                job.cancel();
                            }
                        }
                        ui.spinner();
                    } else if ui
                        .add_enabled(
                            any && target.as_ref().is_some_and(|p| p.is_file()),
                            egui::Button::new(RichText::new(tr("Analizar")).strong()),
                        )
                        .clicked()
                    {
                        self.start_analysis();
                    }
                    ui.label(RichText::new(&self.analysis_status).color(MUTED).small());
                });
            },
        );
        // The prefs are global; persist them right away like the update switch.
        if self.lib.analysis != prefs_before {
            self.save_library();
        }

        let Some(report) = self.analysis_report.clone() else {
            return;
        };
        card(ui, tr("Resultado"), "", |ui| {
            ui.label(RichText::new(report.bsp.display().to_string()).color(TEXT));
            ui.label(RichText::new(&report.stats).color(MUTED).small());
        });
        for section in &report.sections {
            self.ui_analysis_section(ui, &report, section);
        }
    }

    fn ui_analysis_section(
        &mut self,
        ui: &mut egui::Ui,
        report: &analysis::Report,
        section: &analysis::Section,
    ) {
        let (tag, color) = match section.level {
            analysis::Level::Ok => (tr("bien"), OK),
            analysis::Level::Info => ("info", ACCENT),
            analysis::Level::Warn => (tr("revisar"), WARN),
            analysis::Level::Error => (tr("problema"), ERR),
        };
        card(ui, tr(section.title), "", |ui| {
            ui.horizontal(|ui| {
                chip(ui, tag, color);
                ui.add(egui::Label::new(RichText::new(&section.summary).color(TEXT)).wrap());
            });
            if !section.advice.is_empty() && section.level != analysis::Level::Ok {
                ui.add_space(4.0);
                ui.add(
                    egui::Label::new(RichText::new(tr(section.advice)).color(MUTED).small()).wrap(),
                );
            }
            if section.findings.is_empty() {
                return;
            }
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                let dir = report.bsp.parent().map(|p| p.to_path_buf());
                let stem = report
                    .bsp
                    .file_stem()
                    .map(|s| s.to_string_lossy().into_owned())
                    .unwrap_or_else(|| tr("mapa").into());
                if ui
                    .button(tr("Guardar pointfile"))
                    .on_hover_text(tf!(
                        "Escribe {stem}_{key}.pts junto al .bsp. En J.A.C.K. o Hammer: Map > \
                         Load Pointfile y elige ese archivo. Cada estrella marca un punto de \
                         la lista.",
                        stem,
                        key = section.key
                    ))
                    .clicked()
                {
                    if let Some(dir) = &dir {
                        let path = dir.join(format!("{stem}_{}.pts", section.key));
                        self.analysis_status =
                            match analysis::write_pointfile(&path, &section.findings) {
                                Ok(()) => {
                                    reveal_in_explorer(&path);
                                    tf!("Pointfile guardado: {path}", path = path.display())
                                }
                                Err(e) => {
                                    tf!("No pude escribir {path}: {e}", path = path.display(), e)
                                }
                            };
                    }
                }
                let map = PathBuf::from(self.opts.map_path.trim());
                let map_pts = map.with_extension("pts");
                if map.file_stem() == report.bsp.file_stem()
                    && map.parent().is_some_and(|p| p.is_dir())
                    && ui
                        .button(tf!(
                            "Como {file}",
                            file = map_pts.file_name().unwrap_or_default().to_string_lossy()
                        ))
                        .on_hover_text(tr(
                            "Lo guarda con el nombre que el editor abre directo con Load \
                             Pointfile, junto al .map. Reemplaza el rastro del último leak.",
                        ))
                        .clicked()
                {
                    self.analysis_status =
                        match analysis::write_pointfile(&map_pts, &section.findings) {
                            Ok(()) => tf!("Pointfile guardado: {path}", path = map_pts.display()),
                            Err(e) => {
                                tf!("No pude escribir {path}: {e}", path = map_pts.display(), e)
                            }
                        };
                }
                ui.label(
                    RichText::new(tf!("{count} puntos", count = section.findings.len()))
                        .color(MUTED)
                        .small(),
                );
            });
            ui.add_space(4.0);
            const SHOWN: usize = 300;
            egui::ScrollArea::vertical()
                .id_source(("analysis", section.key))
                .max_height(260.0)
                .auto_shrink([false, true])
                .show(ui, |ui| {
                    egui::Grid::new(("analysis_grid", section.key))
                        .num_columns(3)
                        .striped(true)
                        .spacing([12.0, 4.0])
                        .show(ui, |ui| {
                            for f in section.findings.iter().take(SHOWN) {
                                ui.label(RichText::new(&f.text).color(TEXT).small());
                                let coords =
                                    format!("{:.0} {:.0} {:.0}", f.pos[0], f.pos[1], f.pos[2]);
                                ui.label(RichText::new(&coords).color(MUTED).small().monospace());
                                if ui
                                    .small_button(tr("Copiar"))
                                    .on_hover_text(tr(
                                        "Copia la coordenada. En el juego, con sv_cheats 1: \
                                         setpos seguido de la coordenada.",
                                    ))
                                    .clicked()
                                {
                                    ui.output_mut(|o| o.copied_text = coords.clone());
                                    self.analysis_status = tf!("Copiado: {coords}", coords);
                                }
                                ui.end_row();
                            }
                        });
                    if section.findings.len() > SHOWN {
                        ui.label(
                            RichText::new(tf!(
                                "y {count} más; el pointfile los incluye todos",
                                count = section.findings.len() - SHOWN
                            ))
                            .color(MUTED)
                            .small(),
                        );
                    }
                });
        });
    }

    fn ui_extra(&mut self, ui: &mut egui::Ui, which: &str) {
        let field = match which {
            "CSG" => &mut self.opts.csg_extra,
            "BSP" => &mut self.opts.bsp_extra,
            "VIS" => &mut self.opts.vis_extra,
            _ => &mut self.opts.rad_extra,
        };
        card(ui, &tf!("Parámetros extra para {which}", which), "", |ui| {
            ui.add(
                egui::TextEdit::singleline(field)
                    .hint_text(tr("admite comillas: -lights \"C:\\Mis mapas\\x.rad\""))
                    .desired_width(f32::INFINITY),
            )
            .on_hover_text(tr(
                "Para flags que no están en la interfaz. Se agregan al final de la línea \
                 de comandos, así que el primero debe empezar con -. Las comillas agrupan \
                 rutas con espacios. Un parámetro mal escrito o una comilla sin cerrar \
                 bloquea la compilación y muestra el error.",
            ));
            if let Some(error) = options::parse_extra_args(field).err() {
                ui.label(RichText::new(error).color(ERR).small());
            }
        });
    }

    fn ui_advice(&mut self, ui: &mut egui::Ui) {
        card(ui, tr("Tu primera compilación"), "", |ui| {
            ui.label(tr(
                "1. Exporta el mapa desde el editor y arrastra el archivo .map a Compilar.",
            ));
            ui.label(tr("2. Usa Borrador para probar, Recomendado para editar o Publicar para el mapa final."));
            ui.label(tr(
                "3. Pulsa F5. Cuando termine, abre la carpeta para encontrar el .bsp.",
            ));
            ui.label(tr(
                "Ctrl+O abre un mapa. Esc cancela la compilación. Registro muestra los detalles.",
            ));
            if ui.button(tr("Elegir mapa")).clicked() && self.job.is_none() && !self.installing {
                self.choose_source();
            }
        });
        card(
            ui,
            tr("Lo que deberías hacer siempre"),
            tr("medido sobre mapas reales; números en docs/BENCHMARKS.md"),
            |ui| {
                for rule in always_rules() {
                    egui::Frame::none()
                        .fill(CARD_HI)
                        .rounding(ROUND)
                        .stroke(egui::Stroke::new(1.0_f32, LINE))
                        .inner_margin(egui::Margin::same(11.0))
                        .show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.label(RichText::new(rule.title).color(ACCENT).strong());
                            ui.add_space(3.0);
                            ui.label(RichText::new(rule.body).color(TEXT).small());
                        });
                    ui.add_space(8.0);
                }
            },
        );
    }

    // ---------------- log panel ----------------

    fn ui_log(&mut self, ui: &mut egui::Ui) {
        if self.last_outcome == Some(RunOutcome::Failed) {
            let tip = Self::failure_tip(&self.log);
            ui.colored_label(WARN, tip);
        }
        let errors = self
            .log
            .iter()
            .filter(|(k, _)| *k == LineKind::Error)
            .count();
        let warns = self
            .log
            .iter()
            .filter(|(k, _)| *k == LineKind::Warning)
            .count();

        ui.horizontal(|ui| {
            ui.label(RichText::new(tr("Salida")).color(TEXT).strong().size(14.5));
            if errors > 0 {
                chip(ui, &tf!("{errors} errores", errors), ERR);
            }
            if warns > 0 {
                chip(ui, &tf!("{warns} avisos", warns), WARN);
            }
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if ui.small_button(tr("Limpiar")).clicked() {
                    self.log.clear();
                }
                if ui.small_button(tr("Copiar")).clicked() {
                    let all: String = self
                        .log
                        .iter()
                        .map(|(_, t)| t.as_str())
                        .collect::<Vec<_>>()
                        .join("\n");
                    ui.output_mut(|o| o.copied_text = all);
                }
                if ui.small_button(tr("Guardar")).clicked() {
                    if let Some(path) = rfd::FileDialog::new()
                        .set_file_name("compile.log")
                        .save_file()
                    {
                        let all: String = self
                            .log
                            .iter()
                            .map(|(_, t)| t.as_str())
                            .collect::<Vec<_>>()
                            .join("\n");
                        self.status = match std::fs::write(&path, all) {
                            Ok(()) => tf!("Log guardado en {path}", path = path.display()),
                            Err(e) => tf!("No pude guardar el log: {e}", e),
                        };
                    }
                }
            });
        });

        ui.add_space(4.0);
        ui.horizontal(|ui| {
            let w = (ui.available_width() - 170.0).max(80.0);
            ui.add(
                egui::TextEdit::singleline(&mut self.log_filter)
                    .desired_width(w)
                    .hint_text(tr("filtrar...")),
            );
            ui.checkbox(&mut self.only_problems, tr("Solo problemas"))
                .on_hover_text(tr("Muestra únicamente errores y avisos."));
        });
        ui.add_space(6.0);

        let needle = self.log_filter.to_ascii_lowercase();
        egui::ScrollArea::vertical()
            .auto_shrink([false, false])
            .stick_to_bottom(true)
            .show(ui, |ui| {
                let mut shown = 0usize;
                for (kind, text) in &self.log {
                    if self.only_problems && !matches!(kind, LineKind::Error | LineKind::Warning) {
                        continue;
                    }
                    if !needle.is_empty() && !text.to_ascii_lowercase().contains(&needle) {
                        continue;
                    }
                    let color = match kind {
                        LineKind::Normal => TEXT,
                        LineKind::Command => FAINT,
                        LineKind::Warning => WARN,
                        LineKind::Error => ERR,
                        LineKind::Success => OK,
                    };
                    ui.label(RichText::new(text).color(color).monospace().size(11.5));
                    shown += 1;
                }
                if shown == 0 {
                    ui.add_space(6.0);
                    ui.label(
                        RichText::new(if self.log.is_empty() {
                            tr(
                                "La salida de las herramientas aparece aquí.\n\nArrastra un .map \
                             sobre la ventana y pulsa Compilar (F5).",
                            )
                        } else {
                            tr("Ninguna línea coincide con el filtro.")
                        })
                        .color(MUTED)
                        .small(),
                    );
                }
            });
    }

    // ---------------- header / footer ----------------

    fn ui_progress(&mut self, ui: &mut egui::Ui) {
        let total_stages = self.enabled_stages().max(1);
        let done = self.done.len();
        let frac = (done as f32 / total_stages as f32).clamp(0.0, 1.0);

        ui.horizontal(|ui| {
            for stage in STAGES.iter() {
                let name = stage.name();
                let enabled = match stage {
                    Stage::Csg => self.opts.run_csg,
                    Stage::Bsp => self.opts.run_bsp,
                    Stage::Vis => self.opts.run_vis,
                    Stage::Rad => self.opts.run_rad,
                };
                let (txt, color) = if let Some(st) = self.done.get(name) {
                    (
                        format!("{name} {}", fmt_secs(st.secs)),
                        if st.ok { OK } else { ERR },
                    )
                } else if self.running_stage == Some(*stage) {
                    let live = self
                        .stage_since
                        .map(|t| t.elapsed().as_secs_f64())
                        .unwrap_or(0.0);
                    (format!("{name} {}", fmt_secs(live)), ACCENT)
                } else if enabled {
                    (name.to_string(), MUTED)
                } else {
                    (tf!("{name} (saltado)", name), FAINT)
                };
                chip(ui, &txt, color).on_hover_text(stage.purpose());
            }

            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if let Some(total) = self.total_secs {
                    ui.label(
                        RichText::new(tf!("total {time}", time = fmt_secs(total)))
                            .color(TEXT)
                            .strong(),
                    );
                } else if let Some(t) = self.run_since {
                    ui.label(
                        RichText::new(tf!(
                            "total {time}",
                            time = fmt_secs(t.elapsed().as_secs_f64())
                        ))
                        .color(MUTED),
                    );
                }
            });
        });

        ui.add_space(6.0);
        let bar = egui::ProgressBar::new(frac)
            .desired_height(6.0)
            .rounding(3.0)
            .fill(match self.last_outcome {
                Some(RunOutcome::Failed) => ERR,
                Some(RunOutcome::Cancelled) => WARN,
                _ => ACCENT,
            });
        ui.add(bar);
    }

    fn ui_header(&mut self, ui: &mut egui::Ui) {
        ui.horizontal(|ui| {
            ui.set_min_height(40.0);
            // Which project is open, and one click to go manage them.
            if let Some(i) = self.active {
                let name = self.lib.projects[i].name.clone();
                let saving = self.dirty_since.is_some();
                if chip(ui, &name, ACCENT)
                    .interact(egui::Sense::click())
                    .on_hover_text(tr("Proyecto abierto. Click para ir a Proyectos."))
                    .clicked()
                {
                    self.tab = Tab::Projects;
                }
                ui.label(
                    RichText::new(if saving {
                        tr("guardando...")
                    } else {
                        tr("guardado")
                    })
                    .color(if saving { MUTED } else { OK })
                    .small(),
                );
            } else if ui
                .add(
                    egui::Button::new(RichText::new(tr("sin proyecto")).color(MUTED).small())
                        .small(),
                )
                .on_hover_text(tr(
                    "Guarda lo que tienes cargado como proyecto para volver a él después.",
                ))
                .clicked()
            {
                self.tab = Tab::Projects;
            }

            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if self.job.is_some() {
                    let btn = egui::Button::new(RichText::new(tr("Cancelar")).strong())
                        .min_size(egui::vec2(176.0, 40.0))
                        .fill(ERR.linear_multiply(0.35))
                        .stroke(egui::Stroke::new(1.0_f32, ERR));
                    if ui.add(btn).on_hover_text("Esc").clicked() {
                        if let Some(j) = &self.job {
                            j.cancel();
                        }
                        self.status = tr("Cancelando...").to_string();
                    }
                    ui.spinner();
                } else {
                    let enabled = self.can_run();
                    let btn = ui.add_enabled(
                        enabled,
                        egui::Button::new(
                            RichText::new(tr("Compilar mapa"))
                                .strong()
                                .size(16.0)
                                .color(if enabled { BG } else { MUTED }),
                        )
                        .min_size(egui::vec2(176.0, 40.0))
                        .fill(if enabled { ACCENT } else { CARD_HI })
                        .stroke(egui::Stroke::new(
                            1.0_f32,
                            if enabled { ACCENT } else { LINE },
                        )),
                    );
                    if btn.clicked() {
                        self.start();
                    }
                    let _ = btn.on_hover_text(if enabled {
                        tr("Compilar ahora (F5)")
                    } else if self.enabled_stages() == 0 {
                        tr("Activa al menos una etapa.")
                    } else if !self.checks.map_ok {
                        tr("Falta un .map válido.")
                    } else if !self.opts.extra_args_errors().is_empty() {
                        tr("Corrige los parámetros extra.")
                    } else {
                        self.checks
                            .plan_errors
                            .first()
                            .map(String::as_str)
                            .unwrap_or(tr("Revisa la configuración de la compilación."))
                    });
                }

                if self.update_found.is_some() {
                    let tag = self
                        .update_found
                        .as_ref()
                        .map(|r| r.tag.clone())
                        .unwrap_or_default();
                    if chip(ui, &tf!("actualizar a {tag}", tag), OK)
                        .interact(egui::Sense::click())
                        .on_hover_text(tr("Hay una release nueva. Click para verla."))
                        .clicked()
                    {
                        self.update_window = true;
                    }
                }

                // Zoom: the whole point of this pair is a 4K screen, where the
                // default egui scale is unreadably small.
                ui.add_space(4.0);
                if ui
                    .small_button("A+")
                    .on_hover_text(tr("Agrandar la interfaz"))
                    .clicked()
                {
                    self.opts.ui_scale = (self.opts.ui_scale + 0.1).min(2.0);
                }
                if ui
                    .small_button("A-")
                    .on_hover_text(tr("Achicar la interfaz"))
                    .clicked()
                {
                    self.opts.ui_scale = (self.opts.ui_scale - 0.1).max(0.7);
                }
                if ui.ctx().screen_rect().width() < 990. {
                    self.ui_language(ui);
                }
            });
        });
    }

    /// Language picker. The button shows the code rather than a word, so it
    /// is found by someone who does not read the language in use.
    fn ui_language(&mut self, ui: &mut egui::Ui) {
        let label = i18n::current().code.to_ascii_uppercase();
        let mut pick = None;
        ui.menu_button(RichText::new(label).small(), |ui| {
            let system = i18n::system();
            let system_name = i18n::LANGS
                .iter()
                .find(|l| l.code == system)
                .map_or("", |l| l.name);
            let auto = tf!("Automático ({name})", name = system_name);
            if ui
                .selectable_label(self.lib.lang.is_empty(), auto)
                .on_hover_text(tr("Usa el idioma del sistema."))
                .clicked()
            {
                pick = Some(String::new());
            }
            ui.separator();
            for lang in i18n::LANGS {
                if ui
                    .selectable_label(self.lib.lang == lang.code, lang.name)
                    .clicked()
                {
                    pick = Some(lang.code.to_string());
                }
            }
        })
        .response
        .on_hover_text(tr("Idioma de la interfaz"));
        if let Some(code) = pick {
            ui.close_menu();
            i18n::set(&code);
            self.lib.lang = code;
            self.save_library();
        }
    }

    fn ui_footer(&mut self, ui: &mut egui::Ui) {
        ui.horizontal(|ui| {
            // The status is free text, so its color comes from its words, in
            // whichever language it was written.
            let lower = self.status.to_lowercase();
            let starts = |key: &str| lower.starts_with(&tr(key).to_lowercase());
            let has = |key: &str| lower.contains(&tr(key).to_lowercase());
            let color = if starts(n_("listo")) || has(n_("guardad")) {
                OK
            } else if has(n_("cancel")) {
                WARN
            } else if has(n_("error"))
                || has(n_("falló"))
                || has(n_("no pude"))
                || starts(n_("falta"))
            {
                ERR
            } else {
                MUTED
            };
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                let mut check_now = false;
                ui.menu_button(tr("Actualizaciones"), |ui| {
                    ui.set_min_width(230.0);
                    ui.label(
                        RichText::new(tf!(
                            "Versión {version}",
                            version = update::Version::current()
                        ))
                        .color(TEXT)
                        .strong(),
                    );
                    if !self.update_status.is_empty() {
                        ui.label(RichText::new(&self.update_status).color(MUTED).small());
                    }
                    ui.separator();
                    if self.update_found.is_some()
                        && ui.button(tr("Ver la actualización")).clicked()
                    {
                        self.update_window = true;
                        ui.close_menu();
                    }
                    if ui
                        .add_enabled(
                            self.update_check.is_none(),
                            egui::Button::new(tr("Buscar ahora")),
                        )
                        .clicked()
                    {
                        check_now = true;
                        ui.close_menu();
                    }
                    let mut auto = self.lib.check_updates;
                    if ui
                        .checkbox(&mut auto, tr("Buscar actualizaciones al abrir"))
                        .on_hover_text(tr(
                            "Al abrir la app se busca una versión nueva. Si existe, se \
                             muestra la release y tú decides si instalarla. Nunca se \
                             actualiza durante un compilado ni sin confirmación.",
                        ))
                        .changed()
                    {
                        self.lib.check_updates = auto;
                        self.save_library();
                    }
                    ui.separator();
                    ui.hyperlink_to(
                        tr("Releases en GitHub"),
                        format!("https://github.com/{}/releases", update::REPO),
                    );
                });
                if check_now {
                    self.start_update_check(true);
                }

                let btn = ui.small_button(tr("Guardar ajustes"));
                if btn.clicked() {
                    self.status = match save_profile(&self.opts) {
                        Ok(()) => tr("Preferencias guardadas.").to_string(),
                        Err(e) => tf!("No pude guardar: {e}", e),
                    };
                }
                let _ = btn.on_hover_text(tr(
                    "Las preferencias se guardan solas al cerrar la ventana y al \
                     empezar una compilación. Este botón solo fuerza el guardado ahora.",
                ));

                let dir = self.result_dir();
                if ui
                    .add_enabled(
                        dir.is_some(),
                        egui::Button::new(tr("Abrir carpeta")).small(),
                    )
                    .on_hover_text(tr("Abre dónde queda el .bsp"))
                    .clicked()
                {
                    if let Some(d) = dir {
                        open_in_explorer(&d);
                    }
                }

                // Whatever room the buttons left over, and not a pixel more.
                ui.with_layout(Layout::left_to_right(Align::Center), |ui| {
                    ui.add(
                        egui::Label::new(RichText::new(&self.status).color(color).small())
                            .truncate(),
                    )
                    .on_hover_text(&self.status);
                });
            });
        });
    }
}

impl eframe::App for App {
    /// eframe calls this when the window closes. Preferences are saved here as
    /// well as on every compile, so the button is only a manual extra.
    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        if let Some(mut job) = self.job.take() {
            job.cancel_and_wait();
        }
        let _ = save_profile(&self.opts);
        self.sync_active_project();
        self.save_library();
    }

    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        self.drain_messages();
        if self.want_attention {
            self.want_attention = false;
            if !ctx.input(|i| i.viewport().focused.unwrap_or(true)) {
                ctx.send_viewport_cmd(egui::ViewportCommand::RequestUserAttention(
                    egui::UserAttentionType::Informational,
                ));
            }
        }
        self.drain_analysis();
        self.sync_active_project();
        self.maybe_check_updates();
        self.drain_update_check();
        self.ui_update_window(ctx);
        self.drain_install(ctx);
        if self.job.is_none() && !self.installing {
            self.handle_drops(ctx);
            if ctx.input_mut(|i| i.consume_key(egui::Modifiers::COMMAND, egui::Key::O)) {
                self.choose_source();
            }
        }

        if (self.opts.ui_scale - self.applied_scale).abs() > 0.001 {
            self.applied_scale = self.opts.ui_scale;
            ctx.set_zoom_factor(self.opts.ui_scale);
        }

        if self.job.is_some() || self.installing || self.analysis_job.is_some() {
            // Keep painting while output streams in and the timers run.
            ctx.request_repaint_after(std::time::Duration::from_millis(80));
        } else {
            // Files can disappear or tools can be replaced outside the app.
            // Wake often enough for the cached preflight to notice without
            // stat'ing every file on every frame.
            ctx.request_repaint_after(std::time::Duration::from_secs(2));
        }

        self.refresh_checks();
        // Keyboard: F5 compiles, Esc cancels.
        if ctx.input(|input| input.key_pressed(egui::Key::F5)) && self.can_run() {
            self.start();
        }
        if ctx.input(|i| i.key_pressed(egui::Key::Escape)) {
            if let Some(j) = &self.job {
                j.cancel();
                self.status = tr("Cancelando...").to_string();
            }
        }

        self.workspace(ctx);
    }
}

/// The window icon, as raw RGBA. Kept pre-decoded next to the .ico so the GUI
/// needs no image decoder at all; both are regenerated by
/// `assets/make_icon.ps1`.
fn window_icon() -> egui::IconData {
    const SIDE: u32 = 64;
    let rgba = include_bytes!("../assets/icon_64.rgba").to_vec();
    debug_assert_eq!(rgba.len(), (SIDE * SIDE * 4) as usize);
    egui::IconData {
        rgba,
        width: SIDE,
        height: SIDE,
    }
}

fn main() -> eframe::Result<()> {
    // The saved language, so the window title and the already-open dialog
    // come out in it too, not just what App draws.
    // Read only: migrating the file waits for the instance lock.
    let lang = library_path()
        .and_then(|path| Library::load_checked(&path).ok())
        .map(|lib| lib.lang)
        .unwrap_or_default();
    i18n::set(&lang);
    let instance_path = state_path("resdhlt-gui.lock")
        .unwrap_or_else(|| std::env::temp_dir().join("resdhlt-gui.lock"));
    let _instance_lock = match acquire_app_instance_lock(&instance_path) {
        Ok(lock) => lock,
        Err(error) => {
            rfd::MessageDialog::new()
                .set_title(tr("ReSDHLT ya está abierto"))
                .set_description(&error)
                .set_level(rfd::MessageLevel::Warning)
                .show();
            return Ok(());
        }
    };

    let native_options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([1280.0, 820.0])
            .with_min_inner_size([760.0, 560.0])
            .with_title(tr("ReSDHLT - compilador de mapas"))
            .with_icon(window_icon())
            .with_drag_and_drop(true),
        ..Default::default()
    };

    eframe::run_native(
        "ReSDHLT",
        native_options,
        // eframe 0.28's app creator returns a Result, so the boxed App has to be
        // wrapped in Ok. Older releases returned the Box directly.
        Box::new(|cc| {
            theme::apply(&cc.egui_ctx);
            Ok(Box::new(App::default()))
        }),
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_second_gui_instance_cannot_take_the_state_lock() {
        let root = std::env::temp_dir().join(format!("resdhlt-app-lock-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let path = root.join("gui.lock");
        let first = acquire_app_instance_lock(&path).unwrap();
        assert!(acquire_app_instance_lock(&path).is_err());
        drop(first);
        assert!(acquire_app_instance_lock(&path).is_ok());
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn copying_the_bundled_tools_overwrites_the_old_ones() {
        let work = std::env::temp_dir().join("resdhlt-tools-copy-test");
        let _ = std::fs::remove_dir_all(&work);
        let from = work.join("bundled");
        let to = work.join("en_uso");
        std::fs::create_dir_all(&from).unwrap();
        std::fs::create_dir_all(&to).unwrap();

        std::fs::write(from.join("sdHLCSG.exe"), "nuevo").unwrap();
        std::fs::write(from.join("sdhlt.fgd"), "nuevo").unwrap();
        std::fs::create_dir(from.join("subcarpeta")).unwrap();
        std::fs::write(to.join("sdHLCSG.exe"), "viejo").unwrap();
        // Something of the mapper's own that has no counterpart: it stays.
        std::fs::write(to.join("mis_wads.cfg"), "mío").unwrap();

        let copied = copy_bundled_tools(&from, &to).unwrap();

        assert_eq!(copied, 2, "solo los archivos, no la subcarpeta");
        assert_eq!(
            std::fs::read_to_string(to.join("sdHLCSG.exe")).unwrap(),
            "nuevo"
        );
        assert_eq!(
            std::fs::read_to_string(to.join("sdhlt.fgd")).unwrap(),
            "nuevo"
        );
        assert_eq!(
            std::fs::read_to_string(to.join("mis_wads.cfg")).unwrap(),
            "mío"
        );

        let _ = std::fs::remove_dir_all(&work);
    }

    #[test]
    fn the_tools_in_use_are_not_stale_against_themselves() {
        // Whatever folder the shipped tools are in, it can never be reported as
        // out of date with respect to itself.
        if let Some(bundled) = bundled_tools_dir() {
            assert!(stale_against_bundled(&bundled).is_none());
        }
    }
}
