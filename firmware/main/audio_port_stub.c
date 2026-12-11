/* audio_port_stub.c - no codec (QEMU / bring-up): the sound design compiles,
 * every cue is a log line at most. */
#include "audio_port.h"
#include "audio.h"
#include "esp_log.h"

static int s_volume = 100, s_saved = 100;
static audio_port_cue_cb_t s_cue_cb;
bool audio_port_init(i2c_master_bus_handle_t bus) { (void)bus; ESP_LOGI("audio", "stub port: %d cues known, nothing plays", SND_COUNT); return false; }
void audio_port_set_cue_cb(audio_port_cue_cb_t cb) { s_cue_cb = cb; }
void audio_port_play(int cue, int pitch_q8) {
    if (s_cue_cb) s_cue_cb(cue, pitch_q8, true);   /* codec 判定之前：stub 无 codec，照样镜像 */
}
void audio_port_stop(int cue) {
    if (s_cue_cb) s_cue_cb(cue, 0, false);
}
void audio_port_prewarm(void) {}
void audio_port_preview_volume(int pct) { s_volume = pct < 0 ? 0 : pct > 100 ? 100 : pct; }
void audio_port_set_volume(int pct) { s_volume = pct < 0 ? 0 : pct > 100 ? 100 : pct; s_saved = s_volume; }
int  audio_port_volume(void) { return s_volume; }
void audio_port_restore_volume(void) { s_volume = s_saved; }
void audio_port_sleep(void) {}
void audio_port_deep_sleep_pins(void) {}
void audio_port_tune(int codec_ms, int amp_ms, int idle_s) { (void)codec_ms; (void)amp_ms; (void)idle_s; }
bool audio_port_up(void) { return false; }
const char *audio_port_state(void) { return "stub"; }
