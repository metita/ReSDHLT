//! Compile options, what each one does, and the presets.
//!
//! The advice here is not folklore. Where a number is quoted it was measured on
//! real CS 1.6 maps with the tools in this repository; see docs/BENCHMARKS.md
//! for the raw figures and docs/FPS_Y_TOOL_TEXTURES.md for the FPS side.

use std::mem::take;
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

use crate::i18n::tr;

/// Subfolder that holds everything a compile produces except the .bsp: logs,
/// the portal file, the .p0-.p3 intermediates and the copied .map.
pub const WORK_SUBDIR: &str = "intermedios";

/// Keep the one-click CPU setting within the same range as the thread slider.
pub const MAX_GUI_THREADS: u32 = 64;

// Tool defaults. An option at its default is left off the command line, so
// these must match sdHLCSG/qcsg.cpp and sdHLRAD/qrad.h.
pub const DEFAULT_CONVEXGAP: f32 = 0.2;

/// 1: vismatrix sparse -> auto, GPU off -> on (0.15.0).
pub const DEFAULTS_REV: u32 = 1;
pub const DEFAULT_AO_SCALE: f32 = 32.0;
pub const DEFAULT_AO_GAIN: f32 = 1.0;
pub const DEFAULT_AO_LEVEL: u32 = 3;
pub const DEFAULT_AO_MINWEIGHT: f32 = 0.045;
pub const DEFAULT_AO_OPACITY: f32 = 1.0;

/// Radiosity visibility matrix method.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum VisMatrix {
    Auto,
    Normal,
    Sparse,
    Off,
}

impl VisMatrix {
    pub fn flag(self) -> &'static str {
        match self {
            VisMatrix::Auto => "auto",
            VisMatrix::Normal => "normal",
            VisMatrix::Sparse => "sparse",
            VisMatrix::Off => "off",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            VisMatrix::Auto => tr("automático (recomendado)"),
            VisMatrix::Normal => tr("normal (rápido, mucha RAM)"),
            VisMatrix::Sparse => tr("sparse (equilibrado)"),
            VisMatrix::Off => tr("off (mapas enormes)"),
        }
    }

    pub fn help(self) -> &'static str {
        match self {
            VisMatrix::Auto => tr(
                "RAD elige solo. Con la GPU activada usa sparse, porque la GPU solo \
                 calcula las transferencias de esa matriz y así gana más. Sin GPU usa \
                 la matriz normal si ocupa hasta 512 MB, y sparse si no.\n\n\
                 La normal responde cada consulta con un bit en vez de una búsqueda: \
                 en ze_elysium bajó MakeScales de 14 a 3.4 s en CPU. Con 43.000 parches \
                 ocupa 112 MB. Para mapas enormes pasa sola a sparse, así que no se \
                 queda sin memoria.\n\n\
                 NO cambia la iluminación resultante.",
            ),
            VisMatrix::Normal => tr(
                "Guarda en memoria, sin comprimir, qué parche de luz ve a qué otro. \
                 Es el más rápido de los tres, pero el consumo de RAM crece con el \
                 cuadrado de la cantidad de parches: en un mapa grande con -chop bajo \
                 puede pedir varios GB y fallar por falta de memoria.\n\n\
                 NO cambia la iluminación resultante, solo cómo se calcula.",
            ),
            VisMatrix::Sparse => tr(
                "Guarda esa misma información comprimida: solo los pares que \
                 realmente se ven. Usa mucha menos RAM a cambio de CPU: cada consulta \
                 es una búsqueda. Automático la elige sola cuando la normal no entra.\n\n\
                 NO cambia la iluminación resultante.",
            ),
            VisMatrix::Off => tr(
                "No construye ninguna matriz: recalcula la visibilidad cada vez que la \
                 necesita. La RAM deja de ser un problema, pero es bastante más lento. \
                 Solo tiene sentido cuando los otros dos se quedan sin memoria.\n\n\
                 NO cambia la iluminación resultante.",
            ),
        }
    }
}

/// Ray-traced ambient occlusion in RAD.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum AoMode {
    Off,
    /// `-ao`: seedee's AO, only on light gathered per sample.
    Direct,
    /// `-aoall`: the same occlusion on all light, texlights and bounces included.
    All,
}

impl AoMode {
    pub fn label(self) -> &'static str {
        match self {
            AoMode::Off => tr("apagada"),
            AoMode::Direct => tr("solo luz directa (-ao)"),
            AoMode::All => tr("toda la luz (-aoall)"),
        }
    }

    pub fn help(self) -> &'static str {
        match self {
            AoMode::Off => tr("Sin oclusión ambiental. RAD escribe lo mismo que siempre."),
            AoMode::Direct => tr(
                "La AO de seedee/SDHLT: oscurece la luz de light, light_spot y \
                 light_environment en rincones y junto a objetos. No toca la luz de las \
                 texlights, así que un mapa iluminado con texlights casi no cambia.",
            ),
            AoMode::All => tr(
                "La misma oclusión aplicada a toda la luz del punto, texlights y rebotes \
                 incluidos. Es la que se nota en mapas iluminados con texlights. En \
                 ze_elysium oscureció el 27% de las caras con un 4% más de tiempo de RAD.",
            ),
        }
    }
}

/// How thorough the VIS stage is.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum VisQuality {
    Fast,
    Normal,
    Full,
}

impl VisQuality {
    pub fn label(self) -> &'static str {
        match self {
            VisQuality::Fast => tr("fast (borrador)"),
            VisQuality::Normal => tr("normal"),
            VisQuality::Full => tr("full (para publicar)"),
        }
    }

    pub fn help(self) -> &'static str {
        match self {
            VisQuality::Fast => tr(
                "Cálculo aproximado de visibilidad. Compila en segundos, pero el PVS \
                 queda de más: el motor dibuja cosas que en realidad no se ven y los \
                 FPS bajan. Solo para comprobar que el mapa carga.",
            ),
            VisQuality::Normal => {
                tr("Cálculo completo estándar. Suficiente mientras construyes el mapa.")
            }
            VisQuality::Full => tr(
                "El PVS más ajustado que las herramientas saben calcular. Tarda más en \
                 compilar y produce MENOS wpoly en juego, es decir más FPS. Úsalo \
                 siempre en la versión que publicas.",
            ),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct ColorGrading {
    pub contrast: f32,
    pub saturation: f32,
    pub exposure: f32,
    pub temperature: f32,
    pub vibrance: f32,
    pub lut: String,
}

impl Default for ColorGrading {
    fn default() -> Self {
        Self {
            contrast: 1.0,
            saturation: 1.0,
            exposure: 0.0,
            temperature: 0.0,
            vibrance: 0.0,
            lut: String::new(),
        }
    }
}

/// Everything the UI can set. Serialised as the saved profile.
///
/// `PartialEq` is what the project auto-save watches: the options are compared
/// against the stored copy each frame, which is cheaper and more reliable than
/// threading a "changed" flag through every widget.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(default)]
pub struct Options {
    // ---- paths ----
    pub map_path: String,
    pub tools_dir: String,
    /// Empty = compile next to the .map.
    pub output_dir: String,
    /// Folder holding the .wad files this map uses.
    pub wad_dir: String,
    /// Resolve the map's WAD list and hand CSG a generated wad.cfg instead of
    /// letting it read the (often broken) paths stored in the map.
    #[serde(alias = "rewrite_wad_key")]
    pub auto_wads: bool,
    /// Give the compile its own folder inside the output folder, named after
    /// the project, with the scratch files in a subfolder of that.
    pub organize_output: bool,
    /// Name of the project this belongs to. Empty means "use the map's name".
    pub project_name: String,

    // ---- shared ----
    pub threads: u32, // 0 = autodetect
    pub chart: bool,
    pub verbose: bool,
    pub low_priority: bool,

    // ---- CSG ----
    pub run_csg: bool,
    pub nowadtextures: bool,
    pub nodeterministic: bool,
    pub worldextent: u32, // 0 = leave default
    pub mergeentities: bool,
    pub mergesize: u32, // longest side a merged group may reach, 0 = no limit
    pub mergeblend: bool,
    pub texchart: bool,
    /// Rebuild non-planar brushes (JACK vertex manipulation) as the editor shows them.
    pub convexfix: bool,
    /// Smallest editor/plane mismatch, in units, that triggers the rebuild.
    pub convexgap: f32,
    /// NULL world faces fully hidden inside a static func_wall.
    pub autonull: bool,
    pub csg_extra: String,

    // ---- BSP ----
    pub run_bsp: bool,
    pub subdivide: u32,
    pub maxnodesize: u32,
    pub leakonly: bool,
    /// Reorder faces to reduce wasted lightmap-atlas space.
    pub lmoptimize: bool,
    /// Cut faces by the lightmap cells they cover instead of every 224 units.
    pub gridsubdivide: bool,
    /// When the map leaks, keep surveying instead of stopping at the first hole.
    pub allleaks: bool,
    pub notjunc: bool,
    pub noclip: bool,
    pub bsp_extra: String,

    // ---- VIS ----
    pub run_vis: bool,
    pub vis_quality: VisQuality,
    pub maxdistance: u32, // 0 = default
    pub vis_extra: String,

    // ---- RAD ----
    pub run_rad: bool,
    pub rad_fast: bool,
    pub extra_sampling: bool,
    pub bounce: u32,
    pub skylevel: u32,
    pub softsky: bool,
    pub chop: f32,
    pub texchop: f32,
    pub smooth: f32,
    pub vismatrix: VisMatrix,
    /// Use the Vulkan RAD backend. Unsupported work falls back to the CPU.
    pub gpu: bool,
    /// Let RAD select CPU/GPU independently for each phase by workload size.
    pub gpu_auto: bool,
    /// Allow direct-light gathering on Vulkan.
    pub gpu_gather: bool,
    /// Allow Sparse transfer-factor generation on Vulkan.
    pub gpu_transfers: bool,
    /// Vulkan physical-device index. -1 lets RAD choose automatically.
    pub gpu_adapter: i32,
    /// Target active time across Vulkan batches. 100 leaves dispatch unpaced.
    pub gpu_duty: u32,
    pub pre25: bool,
    pub nostudioshadow: bool,
    pub studioshadowall: bool,
    pub nostudiolightspot: bool,
    pub profile: bool,
    // Missing fields in older saved projects are not an opt-in.
    #[serde(default)]
    pub incremental: bool,
    #[serde(default)]
    pub face_cache: bool,
    // All four accelerators require explicit consent even on final presets.
    pub light_cache: bool,
    pub adaptive_shadows: bool,
    pub gpu_bounces: bool,
    pub early_convergence: bool,
    pub ao: AoMode,
    pub ao_scale: f32,
    pub ao_gain: f32,
    pub ao_level: u32,
    pub ao_minweight: f32,
    pub ao_opacity: f32,
    pub ao_color: [u8; 3],
    /// Shadow rays per axis for each sample and light; 1 = one hard test.
    pub pcf: u32,
    /// Bilateral limit on the subsample blend; 0 = off.
    pub blurclamp: f32,
    pub grading: ColorGrading,
    pub rad_extra: String,

    // ---- interface ----
    /// Zoom applied to the whole UI. Saved so a 4K user does not have to
    /// re-scale on every launch.
    pub ui_scale: f32,

    /// Which default changes this profile has already been through. Profiles
    /// saved before a default changed carry the old value as if it had been
    /// chosen; `migrate_defaults` moves them once, and only when the old value
    /// is still the old default. Missing in an old file means 0, not the
    /// current revision, hence the field-level default.
    #[serde(default)]
    pub defaults_rev: u32,
}

impl Default for Options {
    fn default() -> Self {
        // These defaults ARE the recommended preset.
        Self {
            map_path: String::new(),
            tools_dir: String::new(),
            output_dir: String::new(),
            wad_dir: String::new(),
            auto_wads: true,
            organize_output: true,
            project_name: String::new(),

            threads: 0,
            chart: true,
            verbose: false,
            low_priority: false,

            run_csg: true,
            // On by default: a map whose textures are embedded works for everyone,
            // with no "missing WAD" on join. See the tooltip for the trade-off.
            nowadtextures: true,
            nodeterministic: false,
            worldextent: 0,
            mergeentities: false,
            mergesize: 1024,
            mergeblend: false,
            texchart: false,
            convexfix: true,
            convexgap: DEFAULT_CONVEXGAP,
            autonull: false,
            csg_extra: String::new(),

            run_bsp: true,
            subdivide: 240,
            maxnodesize: 1024,
            leakonly: false,
            lmoptimize: true,
            gridsubdivide: false,
            allleaks: false,
            notjunc: false,
            noclip: false,
            bsp_extra: String::new(),

            run_vis: true,
            vis_quality: VisQuality::Full,
            maxdistance: 0,
            vis_extra: String::new(),

            run_rad: true,
            rad_fast: false,
            extra_sampling: true,
            bounce: 12,
            skylevel: 6,
            softsky: true,
            chop: 64.0,
            texchop: 32.0,
            smooth: 50.0,
            vismatrix: VisMatrix::Auto,
            // On by default with the automatic policy: RAD picks CPU or GPU per
            // phase by workload and falls back to the CPU without Vulkan. On
            // ze_elysium, 1561 direct lights, RAD went from 88 s to 49 s.
            gpu: true,
            gpu_auto: true,
            gpu_gather: true,
            gpu_transfers: true,
            gpu_adapter: -1,
            gpu_duty: 100,
            // Keep the historical compatibility default. The UI deliberately
            // avoids claiming universal client behaviour: releases should be
            // checked in the exact client/server combination they target.
            pre25: true,
            nostudioshadow: false,
            studioshadowall: false,
            nostudiolightspot: false,
            profile: false,
            incremental: true,
            face_cache: true,
            light_cache: false,
            adaptive_shadows: false,
            gpu_bounces: false,
            early_convergence: false,
            ao: AoMode::Off,
            ao_scale: DEFAULT_AO_SCALE,
            ao_gain: DEFAULT_AO_GAIN,
            ao_level: 2,
            ao_minweight: DEFAULT_AO_MINWEIGHT,
            ao_opacity: DEFAULT_AO_OPACITY,
            ao_color: [0, 0, 0],
            pcf: 1,
            blurclamp: 1.0,
            grading: ColorGrading::default(),
            rad_extra: String::new(),

            ui_scale: 1.0,
            defaults_rev: DEFAULTS_REV,
        }
    }
}

/// Named starting points.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Preset {
    Draft,
    Recommended,
    Release,
    Cinematic,
}

impl Preset {
    pub fn label(self) -> &'static str {
        match self {
            Preset::Draft => tr("Borrador"),
            Preset::Recommended => tr("Recomendado"),
            Preset::Release => tr("Publicar"),
            Preset::Cinematic => tr("Cine"),
        }
    }

    pub fn summary(self) -> &'static str {
        match self {
            Preset::Draft => tr(
                "Lo más rápido posible, para comprobar que el mapa carga y no tiene \
                 leaks. La iluminación queda fea y los FPS peores que los reales: no \
                 juzgues el mapa con esto.",
            ),
            Preset::Recommended => tr(
                "Equilibrio entre calidad y velocidad. VIS completo, -extra, -lmoptimize \
                 y -blurclamp 1 para reducir el sangrado de luz. Conserva tus ajustes de CPU y GPU.",
            ),
            Preset::Cinematic => tr("Máxima calidad. PCF 4, oclusión ambiental de nivel 5 y 16 rebotes. Puede tardar varios minutos por mapa."),
            Preset::Release => tr(
                "Para la versión final que publicas. Suma oclusión ambiental en toda la \
                 luz (-aoall -aolevel 3), PCF 2, caché incremental, sombras automáticas en modelos (-studioshadowall) \
                 y -gridsubdivide.",
            ),
        }
    }

    /// Whether these options are exactly what this preset produces.
    ///
    /// Rather than tracking "which preset was clicked", which goes stale the
    /// moment a slider moves, the preset is re-applied to a copy and compared:
    /// what `apply` preserves (paths, resources, layout, UI scale) is ignored for
    /// free.
    pub fn is_active(self, o: &Options) -> bool {
        let mut expected = o.clone();
        self.apply(&mut expected);
        expected == *o
    }

    /// Quality presets leave the user's hardware choices and grading alone.
    pub fn apply(self, o: &mut Options) {
        *o = Options {
            map_path: take(&mut o.map_path),
            tools_dir: take(&mut o.tools_dir),
            output_dir: take(&mut o.output_dir),
            wad_dir: take(&mut o.wad_dir),
            auto_wads: o.auto_wads,
            organize_output: o.organize_output,
            project_name: take(&mut o.project_name),
            ui_scale: o.ui_scale,
            grading: take(&mut o.grading),
            threads: o.threads,
            low_priority: o.low_priority,
            gpu: o.gpu,
            gpu_auto: o.gpu_auto,
            gpu_gather: o.gpu_gather,
            gpu_transfers: o.gpu_transfers,
            gpu_adapter: o.gpu_adapter,
            gpu_duty: o.gpu_duty,
            ..Options::default()
        };

        match self {
            Preset::Draft => {
                o.lmoptimize = false;
                o.gridsubdivide = false;
                o.vis_quality = VisQuality::Fast;
                o.extra_sampling = false;
                o.rad_fast = true;
                o.bounce = 1;
                o.skylevel = 4;
                o.ao = AoMode::Off;
                o.blurclamp = 0.0;
                o.chart = false;
            }
            Preset::Recommended => { /* defaults already are this */ }
            Preset::Release | Preset::Cinematic => {
                o.gridsubdivide = true;
                o.ao = AoMode::All;
                o.ao_level = 3;
                o.pcf = 2;
                if self == Preset::Cinematic {
                    o.ao_level = 5;
                    o.pcf = 4;
                    o.bounce = 16;
                }
                o.studioshadowall = true;
            }
        }
    }
}

/// Project names are free text but end up as a folder, so the characters
/// Windows refuses are replaced rather than failing the compile.
pub fn sanitize_folder(name: &str) -> String {
    let cleaned: String = name
        .trim()
        .chars()
        .map(|c| match c {
            '<' | '>' | ':' | '"' | '/' | '\\' | '|' | '?' | '*' => '_',
            c if (c as u32) < 32 => '_',
            c => c,
        })
        .collect();
    let cleaned = cleaned.trim_end_matches([' ', '.']).to_string();
    if cleaned.is_empty() {
        "mapa".to_string()
    } else {
        cleaned
    }
}

#[cfg(test)]
#[allow(clippy::field_reassign_with_default, clippy::items_after_test_module)]
mod tests {
    use super::*;

    #[test]
    fn output_layout_puts_the_bsp_alone_and_the_rest_below() {
        let mut o = Options::default();
        o.map_path = r"E:\Mapping\ba_dust_island.map".to_string();
        o.output_dir = r"C:\Users\marce\Desktop\Mapas".to_string();
        o.project_name = "zm_hola".to_string();

        let base = o.output_base().unwrap();
        let work = o.work_dir().unwrap();
        assert!(base.ends_with(r"Mapas\zm_hola"), "{}", base.display());
        assert_eq!(work, base.join(WORK_SUBDIR));

        // No project name: the map names the folder.
        o.project_name.clear();
        assert!(o.output_base().unwrap().ends_with(r"Mapas\ba_dust_island"));

        // Turned off, everything lands in the output folder as before.
        o.organize_output = false;
        assert_eq!(o.output_base().unwrap(), PathBuf::from(&o.output_dir));
        assert_eq!(o.work_dir().unwrap(), PathBuf::from(&o.output_dir));

        // Without an output folder and without the layout, everything is
        // compiled in place, next to the .map.
        o.output_dir.clear();
        assert!(o.output_base().is_none());
        assert!(o.work_dir().is_none());
    }

    #[test]
    fn the_layout_still_applies_without_an_output_folder() {
        let mut o = Options::default();
        o.map_path = r"E:\Mapping\ba_dust_island.map".to_string();
        o.project_name = "zm_hola".to_string();

        // No project subfolder here: the .bsp stays where it has always been,
        // beside the source map. Only the scratch gets moved out of the way.
        let base = o.output_base().unwrap();
        assert_eq!(base, PathBuf::from(r"E:\Mapping"));
        assert_eq!(
            o.work_dir().unwrap(),
            PathBuf::from(r"E:\Mapping\intermedios")
        );

        // A map path with no folder gives nothing to hang the layout on.
        o.map_path = "ba_dust_island.map".to_string();
        assert!(o.output_base().is_none());
        assert!(o.work_dir().is_none());
    }

    #[test]
    fn merging_only_reaches_the_command_line_when_it_is_asked_for() {
        let mut o = Options::default();

        // Off by default, and the size alone means nothing without it.
        o.mergesize = 512;
        assert!(!o.csg_args().iter().any(|a| a.starts_with("-merge")));

        // The default size is left implicit, so the command line stays short.
        o.mergesize = 1024;
        o.mergeentities = true;
        let a = o.csg_args();
        assert!(a.contains(&"-mergeentities".to_string()));
        assert!(!a.iter().any(|a| a == "-mergesize"));

        // A size that is not the default is passed through, 0 included.
        o.mergesize = 0;
        let a = o.csg_args();
        let i = a.iter().position(|a| a == "-mergesize").unwrap();
        assert_eq!(a[i + 1], "0");

        o.mergeblend = true;
        assert!(o.csg_args().contains(&"-mergeblend".to_string()));

        // Blending is a modifier of the merge, never a switch of its own.
        o.mergeentities = false;
        assert!(!o.csg_args().iter().any(|a| a.starts_with("-merge")));
    }

    #[test]
    fn the_texture_report_is_asked_for_on_its_own() {
        let mut o = Options::default();
        assert!(!o.csg_args().contains(&"-texchart".to_string()));

        // It reports, it does not change the bsp, so it depends on nothing else.
        o.texchart = true;
        let a = o.csg_args();
        assert!(a.contains(&"-texchart".to_string()));
        assert!(!a.iter().any(|a| a.starts_with("-merge")));
    }

    #[test]
    fn project_names_survive_becoming_folders() {
        assert_eq!(sanitize_folder("zm_hola"), "zm_hola");
        assert_eq!(sanitize_folder(r"de_dust: beta/3"), "de_dust_ beta_3");
        assert_eq!(sanitize_folder("  raro.  "), "raro");
        assert_eq!(sanitize_folder("   "), "mapa");
    }

    #[test]
    fn extra_arguments_preserve_quoted_paths() {
        let args = parse_extra_args(r#"-lights "C:\My Maps\custom.rad" -scale 2"#).unwrap();
        assert_eq!(args, ["-lights", r"C:\My Maps\custom.rad", "-scale", "2"]);
        assert!(parse_extra_args(r#"-lights "C:\broken.rad"#).is_err());
    }

    #[test]
    fn extra_arguments_reject_a_leading_bare_word() {
        assert!(parse_extra_args("hlcsg -hullfile giant.hull").is_err());
        assert_eq!(
            parse_extra_args("-hullfile giant.hull").unwrap(),
            ["-hullfile", "giant.hull"]
        );
        assert!(parse_extra_args("   ").unwrap().is_empty());
    }

    #[test]
    fn gpu_and_new_bsp_controls_reach_the_command_line() {
        let mut options = Options::default();
        options.lmoptimize = true;
        options.allleaks = true;
        assert!(!options.bsp_args().contains(&"-gridsubdivide".to_string()));
        options.gridsubdivide = true;
        assert!(options.bsp_args().contains(&"-gridsubdivide".to_string()));
        assert!(options.bsp_args().contains(&"-lmoptimize".to_string()));
        assert!(options.bsp_args().contains(&"-allleaks".to_string()));

        options.gpu = true;
        options.gpu_auto = false;
        options.gpu_gather = false;
        options.gpu_adapter = 2;
        let args = options.rad_args();
        let gpu = args.iter().position(|arg| arg == "-gpu").unwrap();
        let adapter = args.iter().position(|arg| arg == "-gpuadapter").unwrap();
        assert!(adapter > gpu);
        assert_eq!(args[adapter + 1], "2");
        assert!(args.contains(&"-nogpu-gather".to_string()));
        assert!(!args.contains(&"-nogpu-transfers".to_string()));
    }

    #[test]
    fn gpu_auto_is_the_safe_gui_default() {
        let mut options = Options::default();
        options.gpu = true;
        let args = options.rad_args();
        assert!(args.contains(&"-gpuauto".to_string()));
        assert!(!args.contains(&"-gpu".to_string()));
    }

    #[test]
    fn gpu_duty_is_optional_and_round_trips() {
        let mut opts: Options = serde_json::from_str(r#"{"gpu":true,"gpu_auto":false}"#).unwrap();
        let has_duty = |o: &Options| o.rad_args().iter().any(|a| a == "-gpuduty");
        assert_eq!(opts.gpu_duty, 100);
        assert!(!has_duty(&opts));

        for duty in [1, 50, 99] {
            opts.gpu_duty = duty;
            let json = serde_json::to_string(&opts).unwrap();
            let saved: Options = serde_json::from_str(&json).unwrap();
            assert_eq!(saved, opts);
            let args = saved.rad_args();
            assert!(args.iter().any(|a| a == "-gpu"));
            assert!(args
                .windows(2)
                .any(|w| w[0] == "-gpuduty" && w[1] == duty.to_string()));
        }

        opts.gpu = false;
        assert!(!has_duty(&opts));
        opts.gpu = true;
        opts.gpu_transfers = false;
        assert!(has_duty(&opts));
        opts.gpu_gather = false;
        assert!(!has_duty(&opts));
        opts.gpu_transfers = true;
        assert!(has_duty(&opts));
        opts.gpu_duty = 100;
        assert!(!has_duty(&opts));
    }

    #[test]
    fn first_launch_limits_work_without_changing_legacy_profiles() {
        let fresh = Options::first_launch();
        assert!(fresh.gpu_auto && fresh.gpu && fresh.low_priority);
        assert_eq!(fresh.gpu_duty, 50);
        assert!((1..=MAX_GUI_THREADS).contains(&fresh.threads));
        assert!(Preset::Recommended.is_active(&fresh));
        let old: Options = serde_json::from_str(r#"{"threads":3,"gpu":false}"#).unwrap();
        assert!(!old.gpu);
        assert_eq!((old.threads, old.gpu_duty), (3, 100));
    }

    #[test]
    fn moderate_resources_keep_quality_and_limit_all_stages() {
        let mut opts = Options::default();
        Preset::Cinematic.apply(&mut opts);
        opts.gpu = false;
        opts.gpu_auto = false;
        opts.gpu_gather = false;
        opts.gpu_transfers = false;
        opts.gpu_adapter = 2;
        for (available, expected) in [(0, 1), (1, 1), (3, 1), (11, 5), (256, 64), (12, 6)] {
            opts.use_moderate_resources(available);
            assert_eq!(opts.threads, expected);
        }
        assert!(Preset::Cinematic.is_active(&opts));
        assert!(opts.gpu && opts.gpu_auto && opts.gpu_gather && opts.gpu_transfers);
        assert_eq!(opts.gpu_adapter, 2);
        for args in [
            opts.csg_args(),
            opts.bsp_args(),
            opts.vis_args(),
            opts.rad_args(),
        ] {
            assert!(args.windows(2).any(|w| w == ["-threads", "6"]));
            assert!(args.iter().any(|v| v == "-low"));
        }
        let args = opts.rad_args();
        assert!(args.iter().any(|v| v == "-gpuauto"));
        assert!(args.windows(2).any(|w| w == ["-gpuduty", "50"]));
    }

    #[test]
    fn quality_presets_preserve_custom_hardware_settings() {
        let mut opts = Options {
            threads: 3,
            low_priority: true,
            gpu: false,
            gpu_auto: false,
            gpu_gather: false,
            gpu_transfers: false,
            gpu_adapter: 2,
            gpu_duty: 35,
            ..Options::default()
        };
        for preset in [
            Preset::Draft,
            Preset::Recommended,
            Preset::Release,
            Preset::Cinematic,
        ] {
            preset.apply(&mut opts);
            assert!(preset.is_active(&opts));
            assert_eq!(opts.threads, 3);
            assert!(opts.low_priority);
            assert!(!opts.gpu && !opts.gpu_auto && !opts.gpu_gather && !opts.gpu_transfers);
            assert_eq!((opts.gpu_adapter, opts.gpu_duty), (2, 35));
            assert!(opts.rad_args().iter().all(|a| !a.starts_with("-gpu")));
        }
    }

    #[test]
    fn paths_are_trimmed_before_a_plan_is_saved() {
        let mut options = Options::default();
        options.map_path = "  C:\\maps\\test.map  ".to_string();
        options.tools_dir = "  C:\\tools  ".to_string();
        options.output_dir = " C:\\out ".to_string();
        options.wad_dir = " C:\\wads ".to_string();
        options.normalize_paths();
        assert_eq!(options.map_path, r"C:\maps\test.map");
        assert_eq!(options.tools_dir, r"C:\tools");
        assert_eq!(options.output_dir, r"C:\out");
        assert_eq!(options.wad_dir, r"C:\wads");
    }
}

/// One row of advice shown in the "always do this" panel.
pub struct Rule {
    pub title: &'static str,
    pub body: &'static str,
}

pub fn always_rules() -> Vec<Rule> {
    vec![
        Rule {
            title: tr("Elige cuántos recursos usar"),
            body: tr(
                "En Compilar, el botón «CPU y GPU al 50 %» deja recursos libres para otras \
                 tareas. Puedes ajustar los hilos en esa misma pestaña y el tiempo activo \
                 de la GPU en RAD. Los presets conservan estos ajustes.",
            ),
        },
        Rule {
            title: tr("Define el cliente objetivo para -pre25"),
            body: tr(
                "El flag cambia el limiter de luz para compatibilidad con motores \
                   anteriores al aniversario 25. Sigue activado como default histórico, \
                   pero no asumas que una configuración sirve para todos los forks: prueba \
                   las zonas más brillantes con el cliente y servidor reales donde vas a \
                   publicar.",
            ),
        },
        Rule {
            title: tr("VIS en 'full' para lo que publicas"),
            body: tr(
                "VIS es lo único que decide cuánto le pide el mapa al motor en cada \
                   frame. 'full' tarda más en compilar y da menos wpoly en juego. \
                   Compila con 'fast' mientras construyes si quieres, pero nunca \
                   publiques un mapa con VIS rápido.",
            ),
        },
        Rule {
            title: tr("No toques -subdivide"),
            body: tr(
                "El límite de 240 no es un número conservador: es el techo que impone \
                   MAX_SURFACE_EXTENT. Si lo subes, el mapa deja de cargar en el \
                   software renderer y en el HLDS. Bajarlo genera más caras y baja los \
                   FPS. Déjalo en 240.",
            ),
        },
        Rule {
            title: tr("Los FPS los baja el mapper, no el compilador"),
            body: tr(
                "La fusión de caras del BSP ya elimina entre 19% y 46% de las caras \
                   (medido en tres mapas) y el PVS de VIS ya es casi exacto. Lo que \
                   mueve la aguja es NULL en todo lo que no se ve, y \
                   SOLIDHINT/BEVELHINT en terreno y escaleras. Mira \
                   docs/FPS_Y_TOOL_TEXTURES.md.",
            ),
        },
        Rule {
            title: tr("Más calidad de luz no cuesta FPS"),
            body: tr(
                "RAD no cambia la geometría que dibuja el motor, así que -extra y más \
                   bounces cuestan tiempo de compilación y algo de tamaño de BSP, pero \
                   cero FPS en juego. Es el lugar donde puedes ser generoso.",
            ),
        },
        Rule {
            title: tr("Mira el chart cuando compiles en serio"),
            body: tr(
                "Con 'chart' activado las herramientas imprimen cuánto de cada límite \
                   del motor estás usando. Es la forma de enterarte de que vas camino a \
                   un límite antes de chocarlo.",
            ),
        },
    ]
}

fn push_num(args: &mut Vec<String>, flag: &str, value: impl std::fmt::Display) {
    args.push(flag.to_string());
    args.push(value.to_string());
}

/// Splits the free-form argument field without losing quoted paths.
///
/// This intentionally implements the useful, unsurprising subset shared by
/// Windows and Unix command lines: whitespace separates arguments, single and
/// double quotes group text, and a backslash escapes the next quote or
/// backslash. `Command::args` receives the resulting strings directly, so no
/// shell is involved after this point.
pub fn parse_extra_args(extra: &str) -> Result<Vec<String>, String> {
    let mut out = Vec::new();
    let mut current = String::new();
    let mut quote: Option<char> = None;
    let mut chars = extra.chars().peekable();

    while let Some(ch) = chars.next() {
        match ch {
            '\'' | '"' => {
                if quote == Some(ch) {
                    quote = None;
                } else if quote.is_none() {
                    quote = Some(ch);
                } else {
                    current.push(ch);
                }
            }
            '\\' if matches!(chars.peek(), Some('\\' | '\'' | '"')) => {
                current.push(chars.next().expect("peeked character exists"));
            }
            c if c.is_whitespace() && quote.is_none() => {
                if !current.is_empty() {
                    out.push(std::mem::take(&mut current));
                }
            }
            _ => current.push(ch),
        }
    }

    if let Some(q) = quote {
        return Err(tf!("falta cerrar la comilla {q}", q));
    }
    if !current.is_empty() {
        out.push(current);
    }
    // The tools take a bare word as the map, which the GUI already passes, so
    // this would make them reject the real map path as an unknown option.
    if let Some(token) = out.first().filter(|t| !t.starts_with('-')) {
        return Err(tf!(
            "\"{token}\" no es un flag: los flags empiezan con - y el nombre de la herramienta no va aquí",
            token
        ));
    }
    Ok(out)
}

fn push_extra(args: &mut Vec<String>, extra: &str) {
    // Callers validate with `extra_args_errors` before executing. Keeping this
    // helper infallible preserves the small argument-builder API used by the
    // preview and tests; malformed input is kept as one literal argument and
    // can therefore never be reinterpreted as several flags.
    match parse_extra_args(extra) {
        Ok(tokens) => args.extend(tokens),
        Err(_) if !extra.trim().is_empty() => args.push(extra.trim().to_string()),
        Err(_) => {}
    }
}

impl Options {
    /// Start new profiles with a shared-machine budget. Deserialization keeps
    /// the historical defaults for fields missing from existing projects.
    pub fn first_launch() -> Self {
        let mut options = Self::default();
        let threads = std::thread::available_parallelism().map_or(1, |n| n.get());
        options.use_moderate_resources(threads);
        options
    }

    /// One-click resource settings, independent of the current quality preset.
    pub fn use_moderate_resources(&mut self, available_threads: usize) {
        // Zero means all threads to the tools, even on a single-core machine.
        self.threads = (available_threads / 2).clamp(1, MAX_GUI_THREADS as usize) as u32;
        self.low_priority = true;
        self.gpu = true;
        self.gpu_auto = true;
        self.gpu_gather = true;
        self.gpu_transfers = true;
        self.gpu_duty = 50;
    }

    fn shared(&self, args: &mut Vec<String>) {
        if self.threads > 0 {
            push_num(args, "-threads", self.threads);
        }
        if self.chart {
            args.push("-chart".to_string());
        }
        if self.verbose {
            args.push("-verbose".to_string());
        }
        if self.low_priority {
            args.push("-low".to_string());
        }
    }

    pub fn csg_args(&self) -> Vec<String> {
        let mut a = Vec::new();
        self.shared(&mut a);
        if self.nowadtextures {
            a.push("-nowadtextures".to_string());
        }
        if self.nodeterministic {
            a.push("-nodeterministic".to_string());
        }
        if self.worldextent > 0 {
            push_num(&mut a, "-worldextent", self.worldextent);
        }
        if self.mergeentities {
            a.push("-mergeentities".to_string());
            if self.mergesize != 1024 {
                push_num(&mut a, "-mergesize", self.mergesize);
            }
            if self.mergeblend {
                a.push("-mergeblend".to_string());
            }
        }
        if self.texchart {
            a.push("-texchart".to_string());
        }
        if !self.convexfix {
            a.push("-noconvexfix".to_string());
        } else if (self.convexgap - DEFAULT_CONVEXGAP).abs() > 0.001 {
            push_num(&mut a, "-convexgap", self.convexgap);
        }
        if self.autonull {
            a.push("-autonull".to_string());
        }
        push_extra(&mut a, &self.csg_extra);
        a
    }

    pub fn bsp_args(&self) -> Vec<String> {
        let mut a = Vec::new();
        self.shared(&mut a);
        if self.leakonly {
            a.push("-leakonly".to_string());
        }
        if self.lmoptimize {
            a.push("-lmoptimize".to_string());
        }
        if self.gridsubdivide {
            a.push("-gridsubdivide".to_string());
        }
        if self.allleaks {
            a.push("-allleaks".to_string());
        }
        if self.subdivide != 240 {
            push_num(&mut a, "-subdivide", self.subdivide);
        }
        if self.maxnodesize != 1024 {
            push_num(&mut a, "-maxnodesize", self.maxnodesize);
        }
        if self.notjunc {
            a.push("-notjunc".to_string());
        }
        if self.noclip {
            a.push("-noclip".to_string());
        }
        push_extra(&mut a, &self.bsp_extra);
        a
    }

    pub fn vis_args(&self) -> Vec<String> {
        let mut a = Vec::new();
        self.shared(&mut a);
        match self.vis_quality {
            VisQuality::Fast => a.push("-fast".to_string()),
            VisQuality::Normal => {}
            VisQuality::Full => a.push("-full".to_string()),
        }
        if self.maxdistance > 0 {
            push_num(&mut a, "-maxdistance", self.maxdistance);
        }
        push_extra(&mut a, &self.vis_extra);
        a
    }

    pub fn can_cache_faces(&self) -> bool {
        self.incremental && self.ao != AoMode::Direct
    }

    pub fn can_cache_lights(&self) -> bool {
        self.can_cache_faces() && self.gpu && self.gpu_gather
    }

    pub fn can_adapt_shadows(&self) -> bool {
        self.pcf > 1
    }

    pub fn can_bounce_on_gpu(&self) -> bool {
        self.gpu && self.gpu_transfers && self.bounce >= 2
    }

    pub fn rad_args(&self) -> Vec<String> {
        let mut a = Vec::new();
        self.shared(&mut a);
        // Only RAD understands -waddir; CSG reads its WAD list from the map's
        // worldspawn key, which is why the map gets rewritten instead.
        if !self.wad_dir.trim().is_empty() {
            a.push("-waddir".to_string());
            a.push(self.wad_dir.trim().to_string());
        }
        if self.rad_fast {
            a.push("-fast".to_string());
        }
        if self.extra_sampling {
            a.push("-extra".to_string());
        }
        push_num(&mut a, "-bounce", self.bounce);
        push_num(&mut a, "-skylevel", self.skylevel);
        push_num(&mut a, "-softsky", if self.softsky { 1 } else { 0 });
        if (self.chop - 64.0).abs() > 0.01 {
            push_num(&mut a, "-chop", self.chop);
        }
        if (self.texchop - 32.0).abs() > 0.01 {
            push_num(&mut a, "-texchop", self.texchop);
        }
        if (self.smooth - 50.0).abs() > 0.01 {
            push_num(&mut a, "-smooth", self.smooth);
        }
        a.push("-vismatrix".to_string());
        a.push(self.vismatrix.flag().to_string());
        if self.gpu {
            a.push(if self.gpu_auto {
                "-gpuauto".to_string()
            } else {
                "-gpu".to_string()
            });
            if !self.gpu_gather {
                a.push("-nogpu-gather".to_string());
            }
            if !self.gpu_transfers {
                a.push("-nogpu-transfers".to_string());
            }
            if self.gpu_adapter >= 0 {
                push_num(&mut a, "-gpuadapter", self.gpu_adapter);
            }
            let duty = self.gpu_duty.clamp(1, 100);
            if duty < 100 && (self.gpu_gather || self.gpu_transfers) {
                push_num(&mut a, "-gpuduty", duty);
            }
        }
        if self.pre25 {
            a.push("-pre25".to_string());
        }
        if self.nostudioshadow {
            a.push("-nostudioshadow".to_string());
        }
        if self.studioshadowall {
            a.push("-studioshadowall".to_string());
        }
        if self.nostudiolightspot {
            a.push("-nostudiolightspot".to_string());
        }
        if self.incremental {
            a.push("-incremental".to_string());
        }
        if self.face_cache && self.can_cache_faces() {
            a.push("-facecache".to_string());
        }
        if self.light_cache && self.can_cache_lights() {
            a.push("-lightcache".to_string());
        }
        if self.adaptive_shadows && self.can_adapt_shadows() {
            a.push("-adaptshadows".to_string());
        }
        if self.gpu_bounces && self.can_bounce_on_gpu() {
            a.push("-gpubounces".to_string());
        }
        if self.early_convergence && self.bounce >= 2 {
            push_num(&mut a, "-converge", "0.01");
        }
        if self.profile {
            a.push("-profile".to_string());
        }
        if self.ao != AoMode::Off {
            a.push(
                if self.ao == AoMode::All {
                    "-aoall"
                } else {
                    "-ao"
                }
                .to_string(),
            );
            if (self.ao_scale - DEFAULT_AO_SCALE).abs() > 0.001 {
                push_num(&mut a, "-aoscale", self.ao_scale);
            }
            if (self.ao_gain - DEFAULT_AO_GAIN).abs() > 0.001 {
                push_num(&mut a, "-aogain", self.ao_gain);
            }
            if self.ao_level != DEFAULT_AO_LEVEL {
                push_num(&mut a, "-aolevel", self.ao_level);
            }
            if (self.ao_minweight - DEFAULT_AO_MINWEIGHT).abs() > 0.0001 {
                push_num(&mut a, "-aominweight", self.ao_minweight);
            }
            if (self.ao_opacity - DEFAULT_AO_OPACITY).abs() > 0.001 {
                push_num(&mut a, "-aoopacity", self.ao_opacity);
            }
            if self.ao_color != [0, 0, 0] {
                a.push("-aocolor".to_string());
                a.extend(self.ao_color.iter().map(|c| c.to_string()));
            }
        }
        if self.pcf > 1 {
            push_num(&mut a, "-pcf", self.pcf);
        }
        if self.blurclamp > 0.001 {
            push_num(&mut a, "-blurclamp", self.blurclamp);
        }
        let grade = &self.grading;
        let neutral = ColorGrading::default();
        for (flag, value, default) in [
            ("-contrast", grade.contrast, neutral.contrast),
            ("-saturation", grade.saturation, neutral.saturation),
            ("-exposure", grade.exposure, neutral.exposure),
            ("-temperature", grade.temperature, neutral.temperature),
            ("-vibrance", grade.vibrance, neutral.vibrance),
        ] {
            if value != default {
                push_num(&mut a, flag, value);
            }
        }
        if !grade.lut.trim().is_empty() {
            push_num(&mut a, "-lut", grade.lut.trim());
        }
        push_extra(&mut a, &self.rad_extra);
        a
    }

    /// Folder name for this compile: the project's name, or the map's if there
    /// is no project.
    pub fn effective_name(&self) -> String {
        let name = self.project_name.trim();
        if !name.is_empty() {
            return name.to_string();
        }
        Path::new(self.map_path.trim())
            .file_stem()
            .and_then(|n| n.to_str())
            .unwrap_or("mapa")
            .to_string()
    }

    /// Where the finished .bsp ends up.
    ///
    /// With `organize_output` the output folder gets one subfolder per project,
    /// so pointing several maps at the same "Mapas" folder keeps them apart
    /// instead of piling everything together.
    ///
    /// With no output folder the .bsp keeps landing next to the source map,
    /// which is what anyone who leaves the field empty expects. The layout
    /// still applies there: no per-project subfolder (that would move the .bsp
    /// out from under them), but the scratch files do get their own.
    pub fn output_base(&self) -> Option<PathBuf> {
        if !self.uses_output_dir() {
            if !self.organize_output {
                return None;
            }
            return Path::new(self.map_path.trim())
                .parent()
                .filter(|p| !p.as_os_str().is_empty())
                .map(|p| p.to_path_buf());
        }
        let root = PathBuf::from(self.output_dir.trim());
        if self.organize_output {
            Some(root.join(sanitize_folder(&self.effective_name())))
        } else {
            Some(root)
        }
    }

    /// Where the tools actually run. Everything they scatter around lands here.
    pub fn work_dir(&self) -> Option<PathBuf> {
        let base = self.output_base()?;
        if self.organize_output {
            Some(base.join(WORK_SUBDIR))
        } else {
            Some(base)
        }
    }

    /// True when the compile happens on a copy in the output folder rather than
    /// beside the source map.
    pub fn uses_output_dir(&self) -> bool {
        !self.output_dir.trim().is_empty()
    }

    /// Whether CSG will get a generated WAD list. Only needs the switch: the
    /// map's own entries are resolved even without a WAD folder.
    pub fn will_resolve_wads(&self) -> bool {
        self.auto_wads && self.run_csg
    }

    /// Trim path fields once before persisting or constructing a compile plan.
    /// Brings a profile saved before a default changed to the new default,
    /// once, and only where it still holds the old one. Returns whether it
    /// changed anything, so the caller can save.
    pub fn migrate_defaults(&mut self) -> bool {
        if self.defaults_rev >= DEFAULTS_REV {
            return false;
        }
        if self.defaults_rev < 1 {
            if self.vismatrix == VisMatrix::Sparse {
                self.vismatrix = VisMatrix::Auto;
            }
            if !self.gpu {
                self.gpu = true;
                self.gpu_auto = true;
            }
        }
        self.defaults_rev = DEFAULTS_REV;
        true
    }

    pub fn normalize_paths(&mut self) {
        self.grading.lut = self.grading.lut.trim().to_string();
        self.map_path = self.map_path.trim().to_string();
        self.tools_dir = self.tools_dir.trim().to_string();
        self.output_dir = self.output_dir.trim().to_string();
        self.wad_dir = self.wad_dir.trim().to_string();
    }

    /// Syntax errors in any free-form field, labelled by stage for the UI.
    pub fn extra_args_errors(&self) -> Vec<String> {
        [
            ("CSG", &self.csg_extra),
            ("BSP", &self.bsp_extra),
            ("VIS", &self.vis_extra),
            ("RAD", &self.rad_extra),
        ]
        .into_iter()
        .filter_map(|(stage, text)| {
            parse_extra_args(text)
                .err()
                .map(|e| tf!("Parámetros extra de {stage}: {e}.", stage, e))
        })
        .collect()
    }

    /// Problems worth warning about before a compile starts.
    pub fn warnings(&self) -> Vec<String> {
        let mut w = Vec::new();

        if self.subdivide > 240 {
            w.push(tf!(
                "-subdivide {value} pasa el techo de 240. El mapa no cargará en el \
                 software renderer ni en el HLDS.",
                value = self.subdivide
            ));
        }
        if self.vis_quality == VisQuality::Fast {
            w.push(
                tr(
                    "VIS en 'fast': el PVS queda de más y los FPS serán peores que en la \
                 versión real. No publiques así.",
                )
                .to_string(),
            );
        }
        if self.rad_fast {
            w.push(
                tr(
                    "RAD en 'fast': la iluminación es un borrador. No juzgues la luz del \
                 mapa con esto.",
                )
                .to_string(),
            );
        }
        if !self.pre25 {
            w.push(
                tr(
                    "-pre25 desactivado: las zonas más brillantes se verán rotas en \
                 clientes anteriores al 25 aniversario, que son la mayoría.",
                )
                .to_string(),
            );
        }
        if self.leakonly {
            w.push(
                tr(
                    "'leakonly' corta BSP en cuanto termina de buscar leaks: no obtendrás \
                 un mapa jugable.",
                )
                .to_string(),
            );
        }
        if self.notjunc || self.noclip {
            w.push(
                tr(
                    "'notjunc' y 'noclip' están pensadas para pruebas rápidas, no para un \
                 compilado final.",
                )
                .to_string(),
            );
        }
        if self.nodeterministic {
            w.push(
                tr(
                    "Sin determinismo, dos compilados del mismo mapa pueden dar BSPs \
                 distintos. Ahorra ~0.1% de tiempo; casi nunca compensa.",
                )
                .to_string(),
            );
        }
        if self.skylevel >= 8 {
            w.push(
                tr(
                    "-skylevel 8 son 65.538 rayos de cielo por muestra. Es enormemente más \
                 lento y la diferencia con 6 no se ve.",
                )
                .to_string(),
            );
        }
        if self.gpu && self.ao == AoMode::Direct {
            w.push(
                tr(
                    "Con oclusión solo en luz directa (-ao), RAD calcula la luz directa en la \
                 CPU aunque la GPU esté activada. La GPU sigue haciendo las transferencias.",
                )
                .to_string(),
            );
        }
        if !self.convexfix {
            w.push(
                tr(
                    "Sin el arreglo de brushes no planos, los sólidos deformados con vertex \
                 manipulation pueden dejar caras invisibles o rendijas en el juego.",
                )
                .to_string(),
            );
        }
        if !self.auto_wads {
            w.push(
                tr(
                    "WADs automáticos desactivado: CSG va a usar las rutas guardadas en el \
                 .map. Si el mapa viene de otra PC o de otro disco, va a fallar con \
                 'Could not open wad file'.",
                )
                .to_string(),
            );
        }
        w
    }
}

#[cfg(test)]
mod final_quality_tests {
    use super::*;
    #[test]
    fn saved_projects_keep_cache_settings() {
        for (json, incremental, face_cache) in [
            ("{}", false, false),
            (r#"{"incremental":true}"#, true, false),
            (r#"{"incremental":false,"face_cache":true}"#, false, true),
            (r#"{"incremental":true,"face_cache":false}"#, true, false),
            (r#"{"incremental":true,"face_cache":true}"#, true, true),
        ] {
            let opts: Options = serde_json::from_str(json).unwrap();
            assert_eq!(
                (opts.incremental, opts.face_cache),
                (incremental, face_cache)
            );
            let args = opts.rad_args();
            assert_eq!(args.iter().any(|v| v == "-incremental"), incremental);
            assert_eq!(
                args.iter().any(|v| v == "-facecache"),
                incremental && face_cache
            );
        }
    }

    #[test]
    fn all_presets_default_to_exact_caches_without_optional_accelerators() {
        let defaults = Options::default();
        assert!(defaults.incremental && defaults.face_cache);
        let flags = ["-lightcache", "-adaptshadows", "-gpubounces", "-converge"];
        for preset in [
            Preset::Draft,
            Preset::Recommended,
            Preset::Release,
            Preset::Cinematic,
        ] {
            let mut options = Options {
                incremental: false,
                face_cache: false,
                light_cache: true,
                adaptive_shadows: true,
                gpu_bounces: true,
                early_convergence: true,
                ..defaults.clone()
            };
            preset.apply(&mut options);
            for gpu in [true, false] {
                options.gpu = gpu;
                let args = options.rad_args();
                assert!(args.iter().any(|v| v == "-incremental"));
                assert!(args.iter().any(|v| v == "-facecache"));
                assert!(args.iter().all(|v| !flags.contains(&v.as_str())));
            }
        }
    }

    #[test]
    fn accelerators_round_trip_and_follow_their_dependencies() {
        let opts = Options {
            incremental: true,
            face_cache: true,
            light_cache: true,
            adaptive_shadows: true,
            pcf: 2,
            gpu_bounces: true,
            early_convergence: true,
            ..Options::default()
        };
        let mut saved: Options =
            serde_json::from_str(&serde_json::to_string(&opts).unwrap()).unwrap();
        assert_eq!(saved, opts);
        let has = |o: &Options, flag: &str| o.rad_args().iter().any(|a| a == flag);
        for flag in ["-facecache", "-lightcache", "-adaptshadows", "-gpubounces"] {
            assert!(has(&saved, flag));
        }
        assert!(saved
            .rad_args()
            .windows(2)
            .any(|w| w == ["-converge", "0.01"]));
        saved.incremental = false;
        assert!(!has(&saved, "-facecache"));
        assert!(!has(&saved, "-lightcache"));
        saved.incremental = true;
        saved.gpu_gather = false;
        assert!(has(&saved, "-facecache"));
        assert!(!has(&saved, "-lightcache"));
        saved.gpu_gather = true;
        saved.ao = AoMode::Direct;
        assert!(!has(&saved, "-facecache"));
        assert!(!has(&saved, "-lightcache"));
        saved.ao = AoMode::All;
        saved.gpu_transfers = false;
        assert!(!has(&saved, "-gpubounces"));
        saved.gpu_transfers = true;
        saved.gpu = false;
        assert!(has(&saved, "-facecache"));
        assert!(!has(&saved, "-lightcache") && !has(&saved, "-gpubounces"));
        assert!(has(&saved, "-adaptshadows") && has(&saved, "-converge"));
        saved.gpu = true;
        saved.bounce = 1;
        assert!(!has(&saved, "-gpubounces") && !has(&saved, "-converge"));
        saved.pcf = 1;
        saved.softsky = false;
        assert!(!has(&saved, "-adaptshadows"));
        saved.softsky = true;
        saved.skylevel = 5;
        assert!(!has(&saved, "-adaptshadows"));
    }

    #[test]
    fn grading_is_optional_and_survives_presets() {
        let mut opts: Options = serde_json::from_str("{}").unwrap();
        let flags = [
            "-contrast",
            "-saturation",
            "-exposure",
            "-temperature",
            "-vibrance",
            "-lut",
        ];
        assert!(opts.rad_args().iter().all(|a| !flags.contains(&a.as_str())));

        opts.grading.contrast = 1.5;
        opts.grading.saturation = 0.0;
        opts.grading.exposure = -2.0;
        opts.grading.temperature = 0.5;
        opts.grading.vibrance = -0.5;
        opts.grading.lut = "  My Maps/amber.cube  ".into();
        Preset::Release.apply(&mut opts);
        let args = opts.rad_args();
        for (flag, value) in
            flags
                .into_iter()
                .zip(["1.5", "0", "-2", "0.5", "-0.5", "My Maps/amber.cube"])
        {
            assert!(args.windows(2).any(|w| w[0] == flag && w[1] == value));
        }
    }

    #[test]
    fn final_presets_emit_all_quality_flags() {
        for (preset, pcf, level, bounce) in [
            (Preset::Release, "2", "3", "12"),
            (Preset::Cinematic, "4", "5", "16"),
        ] {
            let mut opts = Options::default();
            preset.apply(&mut opts);
            assert!(preset.is_active(&opts));
            let args = opts.rad_args();
            for flag in [
                "-gpuauto",
                "-aoall",
                "-incremental",
                "-facecache",
                "-extra",
                "-studioshadowall",
            ] {
                assert!(args.iter().any(|s| s == flag), "{flag}: {args:?}");
            }
            for (flag, value) in [("-pcf", pcf), ("-bounce", bounce), ("-aolevel", level)] {
                if flag == "-aolevel" && value == DEFAULT_AO_LEVEL.to_string() {
                    continue;
                }
                assert!(
                    args.windows(2).any(|w| w[0] == flag && w[1] == value),
                    "{flag}: {args:?}"
                );
            }
        }
    }
}
