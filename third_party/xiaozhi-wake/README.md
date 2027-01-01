# xiaozhi-wake

Ultra-lightweight **zero-shot, zero-dependency, zero-copy symmetric INT8 Multi-Head Streaming TCN** wake-word engine for ESP32 (`S3 / C3 / C5 / C6 / P4`) and portable MCUs / hosts.

Define **any custom English or Mandarin wake word at runtime** — no per-keyword training, no firmware re-flashing, no TFLite Micro / ONNX Runtime overhead. The decoupled **1–8 head acoustic decoder** is designed so community contributors can train and plug in additional languages (Japanese, Korean, Spanish, German, French, Universal IPA, etc.) without changing the C inference or decoder code.

> **Try it right now in your browser (zero hardware required):**  
> **[https://78.github.io/xiaozhi-wake/demo/](https://78.github.io/xiaozhi-wake/demo/)**  
> Runs the exact same C99 INT8 engine compiled to a standalone `35 KB` WebAssembly module (`100%` bit-exact with ESP32). Test `small` and `tiny` with your computer microphone or any WAV file.

---

## Pretrained Models (`Uni448` Multi-Head)

Both models share the exact same Multi-Head Streaming DS-TCN architecture, `.xzwk` binary format, and C99 engine — only channel width and depth are scaled. **`tiny` also runs on ESP32-S3/P4** when Flash or CPU headroom is tight (e.g. 4 MB Flash boards or reserving compute for camera/UI/voiceprint).

| Model Tier | Release File | INT8 Size | SRAM Arena | Architecture | MCU Latency (`40 ms` step) | Target Devices |
| --- | --- | :---: | :---: | --- | :---: | --- |
| **`tiny`** | `models/xzwk-v1-tiny.xzwk` | **`160 KB`** | `8.0 KB` | `ch=64, hidden=96, 8 blocks` | `19.1 ms` (ESP32-C3 @ 160 MHz, scalar) | ESP32-C3 / C5 / C6 (no PSRAM/SIMD) & lightweight S3 |
| **`small`** | `models/xzwk-v1-small.xzwk` | **`499 KB`** | `19.7 KB` | `ch=128, hidden=144, 10 blocks` | `9.3 ms` (ESP32-S3 @ 240 MHz, PIE SIMD) | ESP32-S3 / P4 (recommended primary model) |

---

## Key Features

1. **4-Zero Embedded Architecture**
   - **Zero-shot & unlimited keywords**: Hot-swap arbitrary wake words and local voice commands in milliseconds with zero fixed keyword cap (`~180 B` per 4-syllable keyword, `~100 B` per 2-syllable command; supports custom allocators or zero-malloc external storage for C++ `std::vector` / PSRAM).
   - **Built-in zero-RAM pronunciation parser (`xz_wake_vocab.h`)**: Parse toneless Mandarin pinyin (`"ni hao xiao zhi"`, `"zuo xia"`) and uppercase English ARPAbet (`"HH EY N OW V AH"`, `"S IH T D AW N"`) plus dialect fuzzy alternates (`zh/z`, `n/l`, `in/ing`, `f/h`) directly on-device (`~2.3 KB` Flash `.rodata`, `0 B` RAM).
   - **Zero-point = 0**: End-to-end symmetric INT8 integer inference from Mel-FBank to Q8 logits; no float matrix multiplies, no interpreter overhead.
   - **Zero-copy**: 16-byte aligned `.xzwk` binary weights read directly from Flash `mmap` or PSRAM. Hand-tuned Xtensa PIE 128-bit SIMD on ESP32-S3 (**2 cycles / 16 MACs**); portable scalar C99 runs real-time on **ESP32-C3 (zero PSRAM, zero FPU/SIMD)**.
   - **Zero-dependency**: Pure C99 (`stdint.h`, `math.h`, `string.h`). Works in ESP-IDF (`>= 5.0`), CMake, Zephyr, STM32, Linux, macOS, and WebAssembly.
2. **2D-Stem 4x Downsampling + Streaming Dilated TCN + 80 ms Micro-Lookahead**
   - Two `3x3 s=2` 2D convolutions compress 40-mel FBank to **40 ms / step (25 FPS)**.
   - Ring-buffer inverted-residual dilated TCN blocks process incrementally per 40 ms step with only **8–20 KB** internal SRAM arena.
   - 2-block 1-frame lookahead (`80 ms` total) gives crisp consonant-vowel context at half the latency of conventional KWS pipelines.
3. **Decoupled Multi-Head CTC Decoder (1–8 Acoustic Heads)**
   - Supports arbitrary language/granularity heads (`xz_wake_head_desc_t`): e.g. Head 0 = Mandarin 406 syllables (`blank=0`), Head 1 = English 40 ARPAbet phonemes (`blank=445`), extensible up to 8 heads without modifying the C decoder.
   - **Bias-invariant Cross-Head Non-Blank Competition (`cross_head_alpha`)**: Computes each head's independent non-blank probability `1 - exp(blk_lp_indep)` (immune to blank-bias drift across heads) to suppress phantom foreign-head triggers during strong speech in another language.
   - **Path-local activity, duration & prefix guards**: Counts active non-blank frames strictly inside the matched DP span (`dp_nb`), enforces minimum span duration (`2N - 1` for syllables, `1.75N` for 6+ phoneme English words), enforces a stricter 3-syllable floor (`zh3_min_token_floor = -4.5`), and requires prefix support on long English keywords (`en_prefix_min_avg = -4.0`, `en_prefix_min_tok = -5.0`).
   - **Runtime anti-false-alarm controls**: global & per-keyword sensitivity offsets, per-keyword enable/disable, `active_head_mask` / `language_mode`, and a 1.0 s sliding `min_pcm_peak` night-silence energy floor.

---

## Benchmarks (Bit-Exact INT8 C99 Engine, Default Calibrated Thresholds)

Evaluated with the exact production C99 engine across **5.23 h** bilingual far-field & conversational negative streams (`4.21 h` AliMeeting + `1.02 h` bilingual far-field speech), `200` far-field MEMS device `"ni hao xiao zhi"` clips (`FarField-200`), `272` zero-shot Mandarin clips (`ZH_20`), `99` English clips (`EN_11` Clean/Far), and `35` hard English adversarial clips (bare `"Alexa"`, mixed-prefix `"ni hao Alexa"`, etc.):

| Model | `FarField-200` (MEMS ZH-4) | `ZH_20` (Zero-Shot ZH) | `EN_11` Clean / Far | Hard EN Adv (`35`) | `5.23 h` Neg FAs (4 ZH / 3 EN kws) |
| --- | :---: | :---: | :---: | :---: | :---: |
| **`small`** (`xzwk-v1-small.xzwk`, `499 KB`) | **`78.5%`** | **`96.0%`** | **`97.0%` / `90.9%`** | **`0 / 35`** | `3` ZH / **`0`** EN |
| **`tiny`** (`xzwk-v1-tiny.xzwk`, `160 KB`) | `68.5%` | `91.5%` | `89.4%` / **`81.8%`** | `1 / 35` | `4` ZH / `0–1` EN |

---

## Wake-Word Design & Default Calibration

Recommended zero-shot wake-word rules:
- **Length**: English **>= 6 phonemes (>= 2 words)** such as `Hey Nova`, `Hey Jarvis`, or `Hi Alexa`; Mandarin **>= 3 syllables** (4 syllables is the sweet spot).
- **Keep each keyword single-language**: Avoid mixing two languages inside one keyword. Bilingual keyword *lists* (e.g. `Hey Nova` and `ni hao xiao zhi` registered side by side) work seamlessly via decoupled Multi-Head decoding, and `lang-mode=auto` skips unused heads automatically when all active keywords belong to one language.

Default calibrated thresholds in `tools/pack_xz_assets.py` (Multi-Head `mode=2`):

| Category | `small` Default | `tiny` Default | Key Guards |
| --- | :---: | :---: | --- |
| English 6–7 phonemes (`EN-Mid`, e.g. `Hey Nova`) | `-2.55` | `-2.60` | `cross_head_alpha`: `0.30 small` / `0.35 tiny`, `en_pref = -4.0 / -5.0` |
| English 8+ phonemes (`EN-Long`, e.g. `Hey Jarvis`, `Hi Alexa`) | `-2.65` | `-2.75` | `min_dur = 14 (560 ms)`, `en_max_blank_gap = 5` |
| Mandarin 2-syllable (`ZH-2`, e.g. `zuo xia` / `wo shou`) | `-2.05` | `-2.35` | Allowed with higher FA risk; >=3 syllables recommended |
| Mandarin 3-syllable (`ZH-3`, e.g. `xiao bei ke` / `hai xiao zhi`) | `-2.45` | `-2.65` | `zh3_min_token_floor = -4.5` (`-5.0` on tiny), `min_dur = 5` |
| Mandarin 4-syllable (`ZH-4`, e.g. `ni hao xiao zhi`) | `-2.80` | `-2.85` | `min_token_floor = -7.0`, `min_dur = 7` |
| Mandarin 5+-syllable (`ZH-5+`, e.g. `zao shang hao xiao zhi`) | `-3.15` | `-3.15` | Blocks TTS self-barge-in |

---

## Quick Start (ESP-IDF)

Add `xiaozhi-wake` to your project's `main/idf_component.yml` directly from GitHub (or via `78/xiaozhi-wake` once published on the ESP Component Registry):

```yaml
dependencies:
  xiaozhi-wake:
    git: https://github.com/78/xiaozhi-wake.git
```

Grab `models/xzwk-v1-tiny.xzwk` (for **ESP32-C3/C5/C6** or tight Flash) or `models/xzwk-v1-small.xzwk` (for **ESP32-S3/P4**), map it from Flash (`esp_partition_mmap` or `EMBED_FILES`; align to 16 bytes for ESP32-S3 SIMD), and include `<xz_wake.h>`:

```c
#include "xz_wake.h"

xz_wake_config_t cfg;
xz_wake_default_config(&cfg);
cfg.min_pcm_peak = 500;                 // Night-silence energy floor (0 disables)
cfg.decoder.sensitivity_offset = 0.0f;  // +0.35 strict | 0.0 balanced | -0.20 sensitive
cfg.decoder.cross_head_alpha = 0.30f;   // 0.30 small | 0.35 tiny

size_t arena_sz = xz_wake_net_required_arena(model_blob, model_size);
void* arena = heap_caps_aligned_alloc(16, arena_sz, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

static xz_wake_t wake;
xz_wake_init(&wake, model_blob, model_size, arena, arena_sz, &cfg);

// Parse pronunciation directly on-device (0 B RAM lookup table in Flash):
uint16_t toks[XZ_WAKE_MAX_KW_TOKENS];
int n_toks = xz_wake_parse_pronunciation("HH EY N OW V AH", toks, XZ_WAKE_MAX_KW_TOKENS);
float thr = xz_wake_recommend_threshold(toks, n_toks, /*is_tiny=*/0);
xz_wake_add_keyword_u16(&wake, 0, "Hey Nova", toks, n_toks, NULL, NULL, 0, thr);

// Feed 16 kHz mono int16 PCM in any chunk size:
xz_wake_result_t res;
if (xz_wake_feed(&wake, pcm, num_samples, &res) > 0) {
    printf("Wake word: %s (id=%d, score=%.2f, peak=%ld)\n",
           res.label, res.keyword_id, res.score, (long)res.pcm_peak);
}

// Release managed keyword allocations when shutting down:
xz_wake_deinit(&wake);
```

### Zero-Malloc / PSRAM External Keyword Storage (C++ `std::vector`, Bare-Metal)

```c
// Allocate each compact keyword (~100-190 B) in caller-owned memory (e.g. PSRAM or static arena)
// and bind arbitrarily many keywords with zero internal malloc():
size_t req = xz_wake_keyword_required_bytes(n_toks, n_toks, cfg.decoder.decode_mode, 0);
void* buf = heap_caps_malloc(req, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
xz_wake_keyword_t* kw = xz_wake_keyword_init(&wake.decoder, buf, req, 0, "Sit down", 0,
                                             toks, n_toks, NULL, NULL, 0, thr);
xz_wake_keyword_t* list[] = {kw};
xz_wake_set_keywords(&wake, list, 1);
```

### Runtime Tuning (No Reload Required)

```c
xz_wake_set_sensitivity_offset(&wake, 0.35f);        // Switch to strict mode
xz_wake_set_min_pcm_peak(&wake, 500);                // Raise silence energy floor
xz_wake_set_language_mode(&wake, XZ_WAKE_LANG_EN_ONLY);
xz_wake_set_active_head_mask(&wake, (1u << 1));      // Generalized Multi-Head bitmask
xz_wake_set_keyword_sensitivity(&wake, 0, 0.15f);    // Per-keyword offset
xz_wake_set_keyword_enabled(&wake, 0, 0);            // Mute keyword without removing
```

---

## Interactive Browser Playground (WebAssembly)

Run the playground locally or visit the hosted demo at **[https://78.github.io/xiaozhi-wake/demo/](https://78.github.io/xiaozhi-wake/demo/)** (`237x realtime` for `small`, `623x realtime` for `tiny`):

```sh
python3 -m http.server 8080
# Open http://localhost:8080/demo/ in Chrome / Safari / Edge
```

Rebuild `demo/xiaozhi_wake.wasm` after editing `src/*.c`:

```sh
./demo/build_wasm.sh
node ./demo/test_wasm_node.mjs
```

---

## Portable CMake / Host Tests

```sh
./tests/run_tests.sh models/xzwk-v1-small.xzwk models/xzwk-v1-tiny.xzwk
```

Or build as a standard C99 static library on Linux / macOS / ARM / RISC-V:

```sh
cmake -B build && cmake --build build
```

---

## Packing Custom Wake Words

```sh
python3 tools/pack_xz_assets.py \
  --xzwk models/xzwk-v1-small.xzwk \
  --multi-head --lang-mode auto --sensitivity balanced --min-pcm-peak 500 \
  --keywords "Hey Nova=HH EY N OW V AH" "Hi Alexa=HH AY AH L EH K S AH" \
  --out assets.bin
```

---

## Training Pipeline & Datasets

The complete PyTorch training, distillation, Quantization-Aware Training (QAT), and `.xzwk` export pipeline is included under [`training/`](training/README.md).

Public open-source corpora used to train `xzwk-v1-small` and `xzwk-v1-tiny`:
- **LibriSpeech** (`train-clean-100` + `train-clean-360`, `464.0 h` EN, OpenSLR SLR12 — **CC BY 4.0**)
- **AISHELL-1** (`150.9 h` ZH, OpenSLR SLR33 — **Apache-2.0**)
- **AISHELL-3** (`78.0 h` ZH, 218 speakers, OpenSLR SLR93 — **Apache-2.0**)
- **AliMeeting** (`Train_Ali_near` + `Train_Ali_far`, `162.0 h` ZH near/far meeting, OpenSLR SLR119 — **CC BY-SA 4.0**)
- **Synthetic Shoebox RIRs** (`400` rooms generated by `training/prep_data.py` — **MIT**)

See [`training/README.md`](training/README.md) for reproduction commands and instructions on extending the 1–8 head architecture to Japanese, Korean, European languages, or Universal IPA.

---

## License

MIT License — see [LICENSE](LICENSE).
