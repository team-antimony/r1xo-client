/* r1xo AMD FidelityFX Super Resolution 1.0 (FSR 1.0) for CoDOL 3.19.26.22 (D3D9 SM3.0).
 *
 * Implements native 3D-scene spatial upscaling (EASU) and contrast-adaptive sharpening (RCAS)
 * between CoDOL 3.19's 3D post-effects pass and 2D/HUD/Scaleform/ImGui composition so the UI
 * stays at full native display resolution across fullscreen, borderless, and windowed modes.
 */
#ifndef R1XO_FSR1_H
#define R1XO_FSR1_H

#ifdef __cplusplus
extern "C" {
#endif

enum r1xo_fsr_mode {
    R1XO_FSR_OFF = 0,
    R1XO_FSR_ULTRA_QUALITY = 1, /* 0.77x (1/1.3) */
    R1XO_FSR_QUALITY = 2,       /* 0.67x (1/1.5) */
    R1XO_FSR_BALANCED = 3,      /* 0.59x (1/1.7) */
    R1XO_FSR_PERFORMANCE = 4,   /* 0.50x (1/2.0) */
    R1XO_FSR_NATIVE_RCAS = 5,   /* 1.00x RCAS sharpen only */
    R1XO_FSR_MODE_COUNT = 6
};

struct r1xo_fsr1_status {
    int mode;              /* configured mode (0..5) */
    int active_mode;       /* last applied resolution mode (0..5) */
    int rcas_enabled;      /* 0|1 */
    float sharpness;       /* 0.0..2.0 stops (0 = sharpest, 0.2 = default) */
    int display_w;
    int display_h;
    int scene_w;
    int scene_h;
    int needs_vid_restart; /* 1 when configured scale differs from active scene RT size */
    int hooks_installed;   /* bitmask: 1=windowParms, 2=resample, 4=postfx, 8=reset, 16=shutdown */
    int easu_ready;
    int rcas_ready;
    unsigned frames_easu;
    unsigned frames_rcas;
};

/* Lifecycle (3.19 only) */
void r1xo_fsr1_install_early_319(void);
void r1xo_fsr1_report_early(void);
void r1xo_fsr1_load_config(void);
void r1xo_fsr1_register(void);
void r1xo_fsr1_release_resources(void);

/* Pure math helpers (also exercised by automated tests) */
float r1xo_fsr1_mode_scale(int mode);
const char *r1xo_fsr1_mode_name(int mode);
void r1xo_fsr1_calc_scene_size(int display_w, int display_h, int mode, int *out_w, int *out_h);
void r1xo_fsr1_easu_constants(float src_w, float src_h, float dst_w, float dst_h,
                              float con0[4], float con1[4], float con2[4], float con3[4]);
float r1xo_fsr1_rcas_sharpness(float stops);

/* UI / DevGui bridge */
void r1xo_fsr1_get_status(struct r1xo_fsr1_status *out_status);
void r1xo_fsr1_set_mode(int mode, int save_ini);
void r1xo_fsr1_set_sharpness(float stops, int save_ini);
void r1xo_fsr1_set_rcas(int enabled, int save_ini);
void r1xo_fsr1_request_apply(void);

#ifdef __cplusplus
}
#endif

#endif /* R1XO_FSR1_H */
