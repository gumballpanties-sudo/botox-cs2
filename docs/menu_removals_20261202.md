# Menu removals: options impossible on CS2 (user 12-02 "remove menu options for stuff that isnt possible in cs2")

Source: agent final reports (BLOCKED items, with evidence in each docs\offsets_<ns>.md / report). Keep the config vars in variables.h (config files stay loadable); remove only the UI.

## Wave 1 (finished modules)

settings tab:
- ~~clantag~~ KEEP (user 12-02 "keep clantag"), runtime still blocked
- botox network: m_botox_network, m_botox_network_skins, m_botox_network_web + typing bubbles m_typing_bubbles* — no transport
- m_bot_names_no_prefix — no userinfo table
- performance: m_performance_threaded_bones, m_performance_force_preload, m_performance_multicore_render, m_performance_skip_unused_records — gone on CS2 / lagcomp
- m_pure_bypass ("sv_pure bypass"), m_aaa_bypass ("insecure bypass") — declined
- m_debugger_visual ("debugger menu") — draws other players' hitboxes (ESP-like), declined
- scaleform styles: m_scaleform* — csgo panels absent on CS2
- skins: stattrak colour + stattrak custom colour (m_weapon_skins_stattrak_color*, m_weapon_skins_stattrak_custom_color*, both sides), sticker image import (m_weapon_skins_sticker_image*, sticker import UI), knife anim swap UI (n_skins::knife_anims_fit users), glove "custom color" seed option
- death particles: m_death_particles_melt_goo, m_death_particles_melt_speed
- deagle spinner: m_deagle_spinner*
- old csgo mods: m_old_csgo* (+ old mods pack list / progress UI)

visuals tab:
- rear mirror: m_rear_mirror*
- recoil overlay: m_recoil_overlay
- disable interp: m_disable_interp
- killfeed air icon: m_killfeed_air_icon (native on CS2)
- classic crosshair outline colour: m_classic_crosshair_outline_color* (CS2 outline always black)
- penetration reticle: m_penetration_reticle — autowall, declined
- dlight: m_dlight* , m_dlight_local*
- lighting modulation lamps: m_lighting_modulation_lamps (rest of lighting modulation stays)
- old shaders: m_old_shaders*
- custom blood / molotov colour: m_custom_blood*, m_custom_molotov* (smoke colour stays)
- viewmodel shift / low fps: m_viewmodel_shift*, m_viewmodel_low*
- weapon sheen "normal" option: m_weapon_sheen_normal (unused)
- skybox list: minecraft sky + clouds entry (needs compiled cubemap + depth)
- net graph items: up, loss, choke, cmd, in/out, sv entries in m_net_graph_items (keep fps, var, ping, tick, server)

movement tab:
- m_no_crouch* (no IN_BULLRUSH on CS2), m_tick_fix* (CS2 fixed 64 tick)
- edgebug delusional / grimoire "mouse fix": m_edgebug_del_mouse_fix, m_edgebug_grim_mouse_fix (do nothing)
- fake pov: m_fake_pov* (whole group)
- pixel calc: m_pixel_calc* (needs dropped route engine)
- route calc: m_route_calc* + route calc page (dropped by user 12-02)
- indicator / detection lists: "zeus bug" and "backstab" entries

## Wave 2 (pending: f_surf, f_oldhuds, f_practice pixel finder retry)
Add here when those agents report.

f_practice round 2 (movement tab, pixel finder group):
- m_pixel_finder_texturebugs, m_pixel_finder_pixeljumps (probes need csgo brush skin / texture names)
- whole map scan: button + m_pixel_finder_map_lines, m_pixel_finder_map_max_dist, m_pixel_finder_map_texturebugs (no brush query on CS2)
- crosshair pixel finder itself STAYS (ported).

surf FINAL (f_surf report 12-02; each checked: no runtime reader in core\features except the indicator lamps noted):
- m_pixel_surf_assist*, m_pixel_surf_assist_point_key, m_bouncee_assist*, m_bounce_assist_key, m_pixel_jump_assist* (only reader = indicators_draw.cpp keybind lamps -> also hide the matching key indicator entries: ast / bast / pjast, index-stable like key_zb / key_bs)
- m_air_freeze, m_air_freeze_key (BLOCKED; also hide its key indicator entry "air freeze" index-stable)
- m_air_align_point_key, m_air_align_ps_length, m_auto_align_pixel_jump
- ALL m_point_* vars (menu_points.cpp point design / shape / gaps / colour rows for ps / hb / pj / tb / aa / calc)
- m_points_render_ps, m_points_render_bounce, m_points_render_aa, m_points_render_calc, m_points_delete (+ _key), m_points_labels, m_points_pulse, m_points_hover_scale, m_points_max_dist, m_points_distance_fade, m_points_distance_shrink, m_points_radius_clr, m_points_radius_color, m_points_glow, m_points_design_size
- KEEP: m_points_size, m_points_fill, m_points_opacity, m_points_thickness, m_points_render_finder (pixel finder dots) and the points HUD score rows (m_points, m_points_appear_speed, m_points_big_font, m_points_position, m_points_readout, m_points_speed, m_points_standalone, m_points_x/y_offset)
- m_tung_surf_snap, m_tung_surf_press, m_tung_surf_readout (tung fake surf BLOCKED; keep tung y6 rows)
- m_wall_climb_park_margin

(older surf draft below superseded by the list above)
surf (user 12-02 "surf: assist and lineups arent needed in cs2"):
- pixelsurf assist, bounce assist (m_bouncee_assist*), pixeljump assist (m_pixel_jump*?), point lineups: placed ps / bounce / pj / aa point lists, point placement keys (e.g. m_air_align_point_key), points world painters + point popup (m_point_* / m_points_* draw rows that only serve placed points; KEEP points HUD trick score rows used by practice\points_hud.cpp). Exact var list comes from f_surf report.

oldhuds: nothing to remove (enemy compass / blips / arrows were never menu options; urt "team overlay" counts = scoreboard info, kept).

menu_points.cpp (route + pixel calc gone, nothing makes calc points):
- "calculator point" style + "render calculator points" (m_point_shape_calc, m_point_gaps_calc, related calc rows)

Wave 1 done 12-02 (menu agent, backups *.bak_20261202_185852); dead stubs knife_anims_fit / route_point_type_name / n_route deleted from menu_deps.cpp by lead.
