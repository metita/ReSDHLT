//! Task-oriented workspace. Advanced editors share the same Options as the quick view.
use super::*;
use egui::{pos2, vec2, Color32, FontId, Frame, Margin, Painter, Pos2, Rect, Sense, Stroke, Ui};

fn ink(p: &Painter, at: Pos2, text: &str, size: f32, color: Color32) {
    p.text(
        at,
        egui::Align2::LEFT_CENTER,
        text,
        FontId::proportional(size),
        color,
    );
}

#[derive(Clone, Copy)]
enum Icon {
    Stack,
    Folder,
    Chart,
    Book,
    Console,
    Tune,
    Bolt,
    Sun,
    Film,
    Play,
}

fn icon(p: &Painter, c: Pos2, kind: Icon, color: Color32, scale: f32) {
    let pt = |x: f32, y: f32| c + vec2(x, y) * scale;
    let pen = Stroke::new(1.65 * scale, color);
    let path = |a: &[(f32, f32)]| {
        p.add(egui::Shape::line(
            a.iter().map(|&(x, y)| pt(x, y)).collect(),
            pen,
        ));
    };
    match kind {
        Icon::Stack => {
            path(&[(-9., -4.), (0., -9.), (9., -4.), (0., 1.), (-9., -4.)]);
            for y in [0., 4.] {
                path(&[(-9., y), (0., y + 5.), (9., y)]);
            }
        }
        Icon::Folder => path(&[
            (-9., 7.),
            (-9., -7.),
            (-3., -7.),
            (0., -4.),
            (9., -4.),
            (9., 7.),
            (-9., 7.),
        ]),
        Icon::Chart => {
            for (x, y) in [(-6., 0.), (0., -8.), (6., -4.)] {
                path(&[(x, y), (x, 8.)]);
            }
        }
        Icon::Book => {
            for d in [1., -1.] {
                path(&[
                    (0., -6.),
                    (d * 4., -8.),
                    (d * 9., -8.),
                    (d * 9., 6.),
                    (d * 4., 6.),
                    (0., 8.),
                    (0., -6.),
                ]);
            }
        }
        Icon::Console => {
            path(&[(-8., -6.), (-2., 0.), (-8., 6.)]);
            path(&[(0., 6.), (9., 6.)]);
        }
        Icon::Tune => {
            for (y, x) in [(-6., -3.), (0., 4.), (6., -1.)] {
                path(&[(-9., y), (x - 2., y)]);
                path(&[(x + 2., y), (9., y)]);
                p.circle_stroke(pt(x, y), 2. * scale, pen);
            }
        }
        Icon::Bolt => path(&[
            (2., -10.),
            (-7., 1.),
            (-1., 1.),
            (-2., 10.),
            (7., -2.),
            (1., -2.),
            (2., -10.),
        ]),
        Icon::Sun => {
            p.circle_stroke(c, 4. * scale, pen);
            for i in 0..8 {
                let a = egui::Vec2::angled(i as f32 * std::f32::consts::FRAC_PI_4) * scale;
                p.line_segment([c + a * 7., c + a * 10.], pen);
            }
        }
        Icon::Film => {
            p.rect_stroke(Rect::from_min_max(pt(-9., -6.), pt(3., 6.)), 2., pen);
            path(&[(3., -2.), (9., -6.), (9., 6.), (3., 2.)]);
        }
        Icon::Play => {
            p.add(egui::Shape::convex_polygon(
                vec![pt(-6., -8.), pt(8., 0.), pt(-6., 8.)],
                color,
                Stroke::NONE,
            ));
        }
    }
}

// A small isometric brush drawing, rendered at the display's own scale.
fn blueprint(p: &Painter, r: Rect) {
    let p = p.with_clip_rect(r);
    let origin = r.center() + vec2(0., 12.);
    let at = |x: f32, y: f32, z: f32| origin + vec2((x - y) * 12., (x + y) * 5.5 - z * 11.);
    for i in -15..16 {
        let v = i as f32;
        for line in [
            [at(v, -16., 0.), at(v, 16., 0.)],
            [at(-16., v, 0.), at(16., v, 0.)],
        ] {
            p.line_segment(line, Stroke::new(1.0_f32, Color32::from_rgb(29, 61, 69)));
        }
    }
    let block = |x: f32, y: f32, w: f32, d: f32, z: f32, h: f32| {
        let a = at(x, y, z + h);
        let b = at(x + w, y, z + h);
        let c = at(x + w, y + d, z + h);
        let e = at(x, y + d, z + h);
        let stroke = Stroke::new(1.0_f32, Color32::from_rgb(83, 191, 178));
        for (points, fill) in [
            (
                vec![e, c, at(x + w, y + d, z), at(x, y + d, z)],
                (24, 66, 72),
            ),
            (
                vec![b, c, at(x + w, y + d, z), at(x + w, y, z)],
                (18, 46, 59),
            ),
            (vec![a, b, c, e], (36, 92, 93)),
        ] {
            p.add(egui::Shape::convex_polygon(
                points,
                Color32::from_rgb(fill.0, fill.1, fill.2),
                stroke,
            ));
        }
    };
    block(-5., -4., 10., 8., -0.55, 0.55);
    block(-5., -4., 5., 4., 0., 2.);
    block(-5., -4., 1., 4., 2., 2.);
    block(-4., -4., 4., 1., 2., 2.);
    block(0., -4., 5., 1., 0., 3.);
    block(4., -3., 1., 3., 0., 3.);
    for i in 0..6 {
        let v = i as f32;
        block(-2., v * 0.5, 2., 0.5, 0., (6. - v) / 3.);
    }
    for x in [1., 4.] {
        block(x, 1., 1., 1., 0., 3.);
    }
    block(1., 1., 4., 1., 3., 1.);
    block(-5., 2., 2., 2., 0., 1.);
    for x in [-5., 5.] {
        for y in [-4., 4.] {
            p.circle_filled(at(x, y, 0.), 2.5, ACCENT);
        }
    }
}

fn advanced(t: Tab) -> bool {
    matches!(t, Tab::Settings | Tab::Csg | Tab::Bsp | Tab::Vis | Tab::Rad)
}

impl App {
    fn nav(&mut self, ui: &mut Ui, compact: bool) {
        let (r, _) = ui.allocate_exact_size(vec2(ui.available_width(), 56.), Sense::hover());
        icon(
            ui.painter(),
            r.left_center() + vec2(21., 0.),
            Icon::Stack,
            ACCENT,
            1.44,
        );
        if !compact {
            ink(
                ui.painter(),
                r.left_center() + vec2(47., 0.),
                "ReSDHLT",
                21.,
                TEXT,
            );
        }
        ui.add_space(15.);
        for (target, glyph) in [
            (Tab::Compile, Icon::Play),
            (Tab::Projects, Icon::Folder),
            (Tab::Analysis, Icon::Chart),
            (Tab::Log, Icon::Console),
            (Tab::Settings, Icon::Tune),
            (Tab::Advice, Icon::Book),
        ] {
            if target == Tab::Settings {
                ui.add_space(9.);
                ui.separator();
                ui.add_space(9.);
            }
            let active = self.tab == target || (target == Tab::Settings && advanced(self.tab));
            let (r, res) = ui.allocate_exact_size(vec2(ui.available_width(), 42.), Sense::click());
            let fg = if active {
                ACCENT
            } else if res.hovered() {
                TEXT
            } else {
                MUTED
            };
            if active || res.hovered() || res.has_focus() {
                ui.painter()
                    .rect_filled(r, 9., if active { ACCENT_DEEP } else { CARD_HI });
            }
            icon(
                ui.painter(),
                r.left_center() + vec2(21., 0.),
                glyph,
                fg,
                0.92,
            );
            if !compact {
                ink(
                    ui.painter(),
                    r.left_center() + vec2(44., 0.),
                    target.label(),
                    15.,
                    fg,
                );
            }
            res.widget_info(|| {
                egui::WidgetInfo::selected(
                    egui::WidgetType::SelectableLabel,
                    true,
                    active,
                    target.label(),
                )
            });
            if res.on_hover_text(target.label()).clicked() {
                self.tab = target;
            }
        }
        if !compact {
            ui.add_space((ui.available_height() - 48.).max(0.));
            ui.separator();
            ui.horizontal(|ui| {
                ui.label(
                    RichText::new(format!("v{}", env!("CARGO_PKG_VERSION")))
                        .color(MUTED)
                        .small(),
                );
                ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                    self.ui_language(ui);
                });
            });
        }
    }

    pub(super) fn choose_source(&mut self) {
        if let Some(path) = pick_file(tr("Mapa"), "map") {
            self.opts.map_path = path;
            self.tab = Tab::Compile;
            self.status = tr("Mapa cargado.").into();
            self.refresh_checks();
        }
    }

    pub(super) fn failure_tip(lines: &[(LineKind, String)]) -> &'static str {
        for (kind, line) in lines {
            if !matches!(kind, LineKind::Error | LineKind::Warning) {
                continue;
            }
            let lower = line.to_ascii_lowercase();
            if lower.contains("leak") && !lower.contains("leakonly") {
                return tr("Busca una abertura al exterior en el editor. Carga el archivo de puntos si se generó.");
            }
            if lower.contains(".wad") || lower.contains("missing texture") {
                return tr(
                    "Comprueba que las texturas existan y revisa la carpeta de WADs en Ajustes.",
                );
            }
            if lower.contains("access denied") || lower.contains("permission denied") {
                return tr("Elige una carpeta de salida donde puedas escribir y cierra los programas que usan el mapa.");
            }
        }
        tr("Revisa el primer error del registro. Puedes copiar el informe para pedir ayuda.")
    }

    fn source_picker(&mut self, ui: &mut Ui) {
        let width = ui.available_width();
        let (r, res) = ui.allocate_exact_size(vec2(width, 184.), Sense::click());
        let over =
            res.hovered() || res.has_focus() || ui.input(|i| !i.raw.hovered_files.is_empty());
        let p = ui.painter();
        p.rect_filled(r, 14., Color32::from_rgb(17, 40, 49));
        if width > 545. {
            blueprint(
                p,
                Rect::from_min_max(
                    pos2(r.right() - (width * 0.42).min(360.), r.top() + 3.),
                    r.max - vec2(10., 3.),
                ),
            );
        }
        p.rect_stroke(
            r,
            14.,
            Stroke::new(
                1.0_f32,
                if over {
                    ACCENT
                } else {
                    Color32::from_rgb(40, 87, 91)
                },
            ),
        );
        let a = r.min + vec2(27., 43.);
        let map = Path::new(self.opts.map_path.trim());
        let chosen = map
            .file_name()
            .and_then(|v| v.to_str())
            .filter(|v| !v.is_empty());
        let clip = p.with_clip_rect(Rect::from_min_max(
            r.min,
            pos2(
                r.left()
                    + if width > 545. {
                        width * 0.57
                    } else {
                        width - 12.
                    },
                r.bottom(),
            ),
        ));
        ink(
            &clip,
            a,
            chosen.unwrap_or(tr("Arrastra tu mapa aquí")),
            21.,
            TEXT,
        );
        let info = if chosen.is_some() {
            self.opts.map_path.as_str()
        } else {
            tr("Archivo .map de Hammer o J.A.C.K.")
        };
        ink(&clip, a + vec2(0., 28.), info, 14., MUTED);
        let b = Rect::from_min_size(a + vec2(0., 59.), vec2(174., 40.));
        p.rect_filled(
            b,
            8.,
            if over {
                Color32::from_rgb(124, 244, 217)
            } else {
                ACCENT
            },
        );
        icon(p, b.left_center() + vec2(22., 0.), Icon::Folder, BG, 0.87);
        let label = if chosen.is_some() {
            tr("Cambiar mapa")
        } else {
            tr("Elegir mapa")
        };
        ink(p, b.left_center() + vec2(43., 0.), label, 15., BG);
        res.widget_info(|| egui::WidgetInfo::labeled(egui::WidgetType::Button, true, label));
        if res
            .on_hover_cursor(egui::CursorIcon::PointingHand)
            .on_hover_text(info)
            .clicked()
        {
            self.choose_source();
        }
    }

    fn quality(&mut self, ui: &mut Ui) {
        let choices = [
            (
                Preset::Draft,
                Icon::Bolt,
                tr("Prueba rápida"),
                Color32::from_rgb(247, 193, 105),
            ),
            (Preset::Recommended, Icon::Stack, tr("Uso diario"), ACCENT),
            (
                Preset::Release,
                Icon::Sun,
                tr("Sombras suaves"),
                Color32::from_rgb(115, 181, 255),
            ),
            (
                Preset::Cinematic,
                Icon::Film,
                tr("Máximo detalle"),
                Color32::from_rgb(197, 160, 255),
            ),
        ];
        let wide = ui.available_width() >= 685.;
        let mut any = false;
        for group in choices.chunks(if wide { 4 } else { 2 }) {
            ui.horizontal(|ui| {
                let n = group.len() as f32;
                let w = (ui.available_width() - ui.spacing().item_spacing.x * (n - 1.)) / n;
                for &(preset, glyph, subtitle, color) in group {
                    let selected = preset.is_active(&self.opts);
                    any |= selected;
                    let (r, res) = ui.allocate_exact_size(
                        vec2(w, if wide { 128. } else { 96. }),
                        Sense::click(),
                    );
                    let p = ui.painter();
                    let hover = res.hovered() || res.has_focus();
                    p.rect_filled(
                        r,
                        11.,
                        if selected {
                            Color32::from_rgb(21, 52, 54)
                        } else if hover {
                            CARD_HI
                        } else {
                            CARD
                        },
                    );
                    p.rect_stroke(
                        r,
                        11.,
                        Stroke::new(
                            if selected { 1.6_f32 } else { 1.0_f32 },
                            if selected || hover { ACCENT } else { LINE },
                        ),
                    );
                    let a = r.min + vec2(17., if wide { 26. } else { 21. });
                    icon(p, a + vec2(10., 0.), glyph, color, 1.04);
                    let check = r.right_top() + vec2(-21., 21.);
                    p.circle_stroke(
                        check,
                        6.5,
                        Stroke::new(1.3_f32, if selected { ACCENT } else { FAINT }),
                    );
                    if selected {
                        p.circle_filled(check, 3.5, ACCENT);
                    }
                    ink(
                        p,
                        r.left_bottom() + vec2(16., -45.),
                        preset.label(),
                        16.,
                        if selected { ACCENT } else { TEXT },
                    );
                    ink(p, r.left_bottom() + vec2(16., -21.), subtitle, 13., MUTED);
                    res.widget_info(|| {
                        egui::WidgetInfo::selected(
                            egui::WidgetType::RadioButton,
                            true,
                            selected,
                            preset.label(),
                        )
                    });
                    if res
                        .on_hover_cursor(egui::CursorIcon::PointingHand)
                        .on_hover_text(preset.summary())
                        .clicked()
                    {
                        preset.apply(&mut self.opts);
                        self.status = tf!("Preset '{name}' aplicado.", name = preset.label());
                        self.refresh_checks();
                    }
                }
            });
        }
        if !any {
            ui.colored_label(
                WARN,
                tr("Ajustes personalizados. Elegir un perfil sustituirá tus cambios."),
            );
        }
    }

    fn pipeline(&self, ui: &mut Ui) {
        ui.add_space(12.);
        ui.horizontal(|ui| {
            ui.label(RichText::new(tr("Etapas")).size(18.).strong());
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if let Some(total) = self.total_secs {
                    ui.label(RichText::new(fmt_secs(total)).color(TEXT));
                } else if let Some(t) = self.run_since {
                    ui.label(RichText::new(fmt_secs(t.elapsed().as_secs_f64())).color(ACCENT));
                }
            });
        });
        let names = [
            tr("Texturas"),
            tr("Geometría"),
            tr("Visibilidad"),
            tr("Iluminación"),
        ];
        let enabled = [
            self.opts.run_csg,
            self.opts.run_bsp,
            self.opts.run_vis,
            self.opts.run_rad,
        ];
        let (r, _) = ui.allocate_exact_size(vec2(ui.available_width(), 66.), Sense::hover());
        let w = r.width() / 4.;
        for (i, stage) in STAGES.iter().enumerate() {
            let seg = Rect::from_min_size(r.min + vec2(w * i as f32, 0.), vec2(w, 64.));
            let st = self.done.get(stage.name());
            let current = self.running_stage == Some(*stage);
            let color = if current {
                ACCENT
            } else if let Some(done) = st {
                if done.ok {
                    OK
                } else {
                    ERR
                }
            } else if enabled[i] {
                MUTED
            } else {
                FAINT
            };
            let pos = seg.left_top() + vec2(0., 9.);
            let p = ui.painter();
            p.rect_filled(
                Rect::from_min_size(pos, vec2(w - 6., 4.)),
                2.,
                if current || st.is_some() { color } else { LINE },
            );
            let name = if w > 100. { names[i] } else { stage.name() };
            ink(p, pos + vec2(0., 21.), name, 14., color);
            let time = if let Some(done) = st {
                fmt_secs(done.secs)
            } else if current {
                tr("En curso").to_owned()
            } else if !enabled[i] {
                tr("Omitida").to_owned()
            } else {
                stage.name().to_owned()
            };
            if w > 100. || time != stage.name() {
                ink(p, pos + vec2(0., 43.), &time, 12., FAINT);
            }
            ui.interact(seg, ui.id().with(i), Sense::hover())
                .on_hover_text(stage.purpose());
        }
    }

    fn home(&mut self, ui: &mut Ui) {
        ui.add_space(4.);
        self.source_picker(ui);
        ui.add_space(14.);
        ui.horizontal(|ui| {
            ui.label(RichText::new(tr("Calidad")).size(18.).strong());
            ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                if ui.link(tr("Ajustes avanzados")).clicked() {
                    self.tab = Tab::Settings;
                }
            });
        });
        ui.add_space(1.);
        self.quality(ui);
        ui.add_space(8.);
        ui.horizontal_wrapped(|ui| {
            ui.label(RichText::new(tr("Uso del equipo")).strong())
                .on_hover_text(tr(
                    "Elige cómo compartir la CPU y la GPU sin cambiar la calidad del mapa.",
                ));
            self.resource_picker(ui, 155.);
            if ui.available_width() >= 480. {
                ui.add(
                    egui::Label::new(
                        RichText::new(self.opts.resource_mode.help())
                            .color(MUTED)
                            .size(13.),
                    )
                    .wrap(),
                );
            }
        });
        ui.add_space(8.);
        Frame::none()
            .fill(CARD)
            .rounding(10.)
            .inner_margin(Margin::symmetric(17., 13.))
            .show(ui, |ui| {
                ui.set_width(ui.available_width());
                ui.horizontal(|ui| {
                    let (r, _) = ui.allocate_exact_size(vec2(25., 42.), Sense::hover());
                    icon(ui.painter(), r.center(), Icon::Folder, MUTED, 1.);
                    let path = self.opts.output_base().or_else(|| {
                        Path::new(self.opts.map_path.trim())
                            .parent()
                            .map(Path::to_path_buf)
                    });
                    let dest = path
                        .map(|x| x.display().to_string())
                        .filter(|s| !s.is_empty())
                        .unwrap_or_else(|| tr("Junto al archivo de origen").to_string());
                    ui.allocate_ui_with_layout(
                        vec2((ui.available_width() - 115.).max(90.), 42.),
                        Layout::top_down(Align::Min),
                        |ui| {
                            ui.spacing_mut().item_spacing.y = 3.;
                            ui.label(RichText::new(tr("Guardar en")).strong());
                            ui.add(
                                egui::Label::new(RichText::new(&dest).color(MUTED).size(13.))
                                    .truncate(),
                            )
                            .on_hover_text(dest);
                        },
                    );
                    ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                        if ui.button(tr("Cambiar")).clicked() {
                            if let Some(dir) = pick_dir() {
                                self.opts.output_dir = dir;
                                self.refresh_checks();
                            }
                        }
                    });
                });
            });
        ui.add_space(6.);
        if self.checks.tools_stale.is_some()
            && ui
                .link(tr("Hay herramientas más recientes. Revisar en Ajustes"))
                .clicked()
        {
            self.tab = Tab::Settings;
        }
        if self.checks.map_ok || !self.opts.map_path.trim().is_empty() || !self.checks.tools_ok {
            if let Some(err) = self.checks.plan_errors.first() {
                ui.colored_label(WARN, err);
                if ui.link(tr("Revisar ajustes")).clicked() {
                    self.tab = Tab::Settings;
                }
            } else if self.can_run() && self.last_outcome.is_none() {
                ui.colored_label(OK, tr("Todo listo para compilar"));
            }
        }
        if !self.game_status.is_empty() {
            ui.label(&self.game_status);
        }
    }

    pub(super) fn workspace(&mut self, ctx: &egui::Context) {
        let width = ctx.screen_rect().width();
        let compact = width < 990.;
        let edit = self.job.is_none() && !self.installing;
        let in_run = self.job.is_some() || self.last_outcome.is_some();
        if width >= 690. {
            egui::SidePanel::left("rail")
                .resizable(false)
                .exact_width(if compact { 66. } else { 206. })
                .frame(
                    Frame::none()
                        .fill(PANEL)
                        .inner_margin(Margin::symmetric(12., 17.)),
                )
                .show(ctx, |ui| {
                    egui::ScrollArea::vertical()
                        .scroll_bar_visibility(egui::scroll_area::ScrollBarVisibility::AlwaysHidden)
                        .show(ui, |ui| self.nav(ui, compact));
                });
        } else {
            egui::TopBottomPanel::top("small").show(ctx, |ui| {
                ui.horizontal(|ui| {
                    ui.menu_button("ReSDHLT", |ui| {
                        for (tab, title) in TABS {
                            if ui.selectable_label(tab == self.tab, tr(title)).clicked() {
                                self.tab = tab;
                                ui.close_menu();
                            }
                        }
                    });
                    self.ui_language(ui);
                    if ui.button("A-").clicked() {
                        self.opts.ui_scale = (self.opts.ui_scale - 0.1).max(0.7);
                    }
                });
            });
        }
        egui::TopBottomPanel::bottom("action_bar")
            .min_height(68.)
            .frame(
                Frame::none()
                    .fill(PANEL)
                    .inner_margin(Margin::symmetric(20., 12.)),
            )
            .show(ctx, |ui| {
                if in_run
                    && (self.tab != Tab::Compile || ctx.screen_rect().height() < 790.)
                    && ui.available_width() > 510.
                {
                    self.ui_progress(ui);
                }
                if ui.available_width() > 540. {
                    ui.set_min_height(44.);
                    self.ui_header(ui);
                } else if let Some(job) = &self.job {
                    ui.horizontal_wrapped(|ui| {
                        Self::pause_button(ui, job);
                        if ui.button(tr("Cancelar")).clicked() {
                            job.cancel();
                        }
                    });
                } else if ui
                    .add_enabled(self.can_run(), egui::Button::new(tr("Compilar mapa")))
                    .clicked()
                {
                    self.start();
                }
                if in_run
                    || self.tab != Tab::Compile
                    || !self.status.starts_with(tr("Elige un mapa para empezar."))
                {
                    ui.horizontal(|ui| {
                        if in_run && self.tab != Tab::Log && ui.link(tr("Ver registro")).clicked() {
                            self.tab = Tab::Log;
                        }
                        if self.last_outcome == Some(RunOutcome::Succeeded)
                            && ui.button(tr("Abrir carpeta")).clicked()
                        {
                            if let Some(dir) = self.result_dir() {
                                open_in_explorer(&dir);
                            }
                        }
                        let issue = self.log.iter().rev().find(|(k, _)| *k == LineKind::Error);
                        let failed = self.last_outcome == Some(RunOutcome::Failed);
                        let msg = if failed {
                            issue.map_or(&self.status, |(_, s)| s)
                        } else {
                            &self.status
                        };
                        ui.add(
                            egui::Label::new(RichText::new(msg).color(if failed {
                                ERR
                            } else {
                                MUTED
                            }))
                            .truncate(),
                        )
                        .on_hover_text(msg);
                    });
                }
            });
        let files = self.tab == Tab::Projects && width >= 1150.;
        if files {
            egui::SidePanel::right("files")
                .default_width(width * 0.31)
                .width_range(300.0..=width * 0.4)
                .frame(Frame::none().fill(PANEL).inner_margin(Margin::same(12.)))
                .show(ctx, |ui| {
                    ui.add_enabled_ui(edit, |ui| self.ui_project_files(ui));
                });
        }
        egui::CentralPanel::default()
            .frame(
                Frame::none()
                    .fill(BG)
                    .inner_margin(Margin::symmetric(if compact { 14. } else { 32. }, 20.)),
            )
            .show(ctx, |ui| {
                if self.tab == Tab::Log {
                    self.ui_log(ui);
                    return;
                }
                egui::ScrollArea::vertical()
                    .id_source(self.tab.label())
                    .auto_shrink([false, false])
                    .show(ui, |ui| {
                        centered_column_w(ui, CONTENT_MAX_W, |ui| {
                            let title = match self.tab {
                                Tab::Compile => tr("Compilar mapa"),
                                t if advanced(t) => tr("Ajustes"),
                                t => t.label(),
                            };
                            ui.label(RichText::new(title).size(28.).color(TEXT).strong());
                            if self.tab == Tab::Compile {
                                ui.label(
                                    RichText::new(tr("Elige un mapa y la calidad de iluminación."))
                                        .size(15.)
                                        .color(MUTED),
                                );
                            }
                            ui.add_space(11.);
                            if advanced(self.tab) {
                                tab_strip(
                                    ui,
                                    &mut self.tab,
                                    &[
                                        (Tab::Settings, tr("General")),
                                        (Tab::Csg, "CSG"),
                                        (Tab::Bsp, "BSP"),
                                        (Tab::Vis, "VIS"),
                                        (Tab::Rad, "RAD"),
                                    ],
                                );
                                ui.add_space(8.);
                                if self.tab == Tab::Settings && ui.available_width() > 545. {
                                    self.ui_footer(ui);
                                    ui.add_space(6.);
                                }
                            }
                            ui.add_enabled_ui(edit || self.tab == Tab::Advice, |ui| {
                                let m = Metrics::for_width(ui.available_width() - 28.);
                                match self.tab {
                                    Tab::Compile => self.home(ui),
                                    Tab::Projects => {
                                        self.ui_projects(ui, &m);
                                        if !files {
                                            ui.separator();
                                            ui.allocate_ui(
                                                vec2(ui.available_width(), 440.),
                                                |ui| self.ui_project_files(ui),
                                            );
                                        }
                                    }
                                    Tab::Settings => self.ui_compile(ui, &m),
                                    Tab::Csg => self.ui_csg(ui, &m),
                                    Tab::Bsp => self.ui_bsp(ui, &m),
                                    Tab::Vis => self.ui_vis(ui, &m),
                                    Tab::Rad => self.ui_rad(ui, &m),
                                    Tab::Analysis => self.ui_analysis(ui, &m),
                                    Tab::Advice => self.ui_advice(ui),
                                    Tab::Log => {}
                                }
                            });
                            if self.tab == Tab::Compile
                                && (!in_run || ctx.screen_rect().height() >= 790.)
                            {
                                self.pipeline(ui);
                            }
                        });
                    });
            });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn task_views_render_at_compact_and_desktop_sizes() {
        let ctx = egui::Context::default();
        theme::apply(&ctx);
        let mut app = App::from_state(Options::default(), Library::default(), None, String::new());
        for size in [vec2(760., 560.), vec2(1280., 820.), vec2(580., 470.)] {
            for (tab, _) in TABS {
                app.tab = tab;
                let input = egui::RawInput {
                    screen_rect: Some(Rect::from_min_size(Pos2::ZERO, size)),
                    ..Default::default()
                };
                let output = ctx.run(input, |ctx| app.workspace(ctx));
                assert!(!output.shapes.is_empty());
            }
        }
    }

    #[test]
    fn problem_advice_only_uses_diagnostics() {
        let mut lines = vec![(LineKind::Command, "csg -wadinclude room.wad".into())];
        let generic = App::failure_tip(&lines);
        lines.push((LineKind::Error, "LEAK in hull 0".into()));
        assert_ne!(App::failure_tip(&lines), generic);
        lines[1].1 = "missing room.wad".into();
        assert_ne!(App::failure_tip(&lines), generic);
    }
}
