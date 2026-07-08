## FRONT 5 — Local LLM Stack for GTX 1080 Ti (Phyriager)

### (c) Runtime constraints on Pascal / compute capability 6.1 — the load-bearing finding

| Runtime | Pascal (cc 6.1) status | Evidence |
|---|---|---|
| **llama.cpp (CUDA backend)** | Fully works, mature. Flash Attention runs via a **non-tensor-core "vec" fallback** kernel (Pascal has no MMA/WMMA units), limited to head sizes 64/128, and has a **documented crash bug beyond ~24K context** specifically on Pascal. | https://github.com/ggml-org/llama.cpp/discussions/19248 , https://github.com/ggml-org/llama.cpp/issues/22032 |
| **Ollama** (wraps llama.cpp) | Officially supported — min compute capability **5.0+**; driver **570+** recommended for the 5.0-6.2 band that includes the 1080 Ti. | https://docs.ollama.com/gpu |
| **vLLM** | **Not officially supported.** Hard-requires cc ≥7.0 because of a flash-attention dependency. A community PR (#4409) adds partial Pascal support but drops triton-dependent features (e.g. prefix caching); real users report giving up after a full day trying to force it. | https://github.com/vllm-project/vllm/issues/19542 , https://github.com/vllm-project/vllm/issues/963 , https://github.com/vllm-project/vllm/pull/4409 |
| **exllamav2** | No confirmed/documented Pascal support found. Its predecessor (exllama) explicitly warns Pascal-or-older GPUs with "poor FP16" won't perform well. Aphrodite Engine (built on exllamav2 kernels) *claims* Pascal (1080/P100) support, but only via a secondary deployment blog, not Aphrodite's own docs — **unverified**. | https://github.com/turboderp/exllama , https://www.spheron.network/blog/deploy-aphrodite-engine-gpu-cloud/ (secondary) |

**Bottom line:** llama.cpp (raw or via Ollama) is the only realistic runtime for this GPU. Do not spend engineering time on vLLM; treat exllamav2/EXL2 as an unproven side-quest.

### (a) Small VLM landscape

- **MiniCPM-V-2.6** — 8B-class (7.61B LLM + 504M projector). Q4_K_M GGUF = **5.7GB total** (4.7GB model + 1.0GB projector). OpenCompass avg **65.2** across 8 benchmarks, claimed to beat GPT-4o-mini/GPT-4V/Gemini-1.5-Pro/Claude-3.5-Sonnet on single-image understanding (vendor claim, not independently reproduced here), strong OCRBench score. https://ollama.com/openbmb/minicpm-v2.6:q4_K_M , https://github.com/openbmb/MiniCPM-V
- **MiniCPM-V-4.6** — confusingly, this is a *much smaller* ~1.2B model (Qwen3.5-0.8B backbone + SigLIP2-400M vision encoder). Language-model file at Q4_K_M is only **529MB** (F16 full = 1.52GB); mmproj vision-encoder file size not disclosed on its HF page. Version number does NOT track capability/size in this family — verify which "MiniCPM-V" you actually mean before quoting numbers. https://huggingface.co/openbmb/MiniCPM-V-4.6-gguf
- **Qwen2.5-VL-7B-Instruct** — Q5_K_M GGUF = **5.4GB**, 125K context window (community quant on Ollama). https://ollama.com/ingu627/Qwen2.5-VL-7B-Instruct-Q5_K_M
- **Qwen3-VL family** — dense variants at 2B/4B/8B/32B (+ MoE 30B-A3B/235B-A22B). Native vision support confirmed for 4B and 8B in Ollama; 256K context, expandable to 1M. Technical report: https://arxiv.org/abs/2511.21631
- **Gemma 4** (successor line to Gemma 3/3n) — E2B/E4B "effective-parameter" elastic edge models are natively multimodal (text+image, and E2B/E4B/12B also natively do video+audio). E2B: ~11.4GB BF16 → ~2.9GB at Q4_0. Official QAT GGUF releases exist. https://ai.google.dev/gemma/docs/core
- **Moondream 2** (2B) — ~5.2GB VRAM in FP16; strong at zero-shot object detection (a task most MLLMs fail) and UI/element localization (ScreenSpot F1@0.5 improved 60.3→80.4 in one study cited by Roboflow). No independently-verified quantized GGUF VRAM number found (gap). https://blog.roboflow.com/moondream-2/ , https://huggingface.co/vikhyatk/moondream2
- **InternVL3(.5) 2B/8B** — GGUF quants exist and are llama.cpp-compatible (community quants from bartowski/QuantStack); no Pascal-specific benchmark found (gap). https://huggingface.co/bartowski/OpenGVLab_InternVL3_5-2B-GGUF
- **MC-scene aptitude for ANY of the above: no direct evidence found** — this is a real gap, not just an omission. Minecraft-agent papers (STEVE-EYE, MineDreamer, OmniJARVIS, JARVIS-VLA) evaluate task/action success, not raw captioning accuracy on vanilla frames. Must be measured empirically.

### (b) Small planner landscape + tool-calling reliability

- **Qwen3 family** (0.6B/1.7B/4B/8B/32B, and newer 3.5/3.6/3.7 lines referenced in mid-2026 sources) is the most-cited local tool-calling option.
- **BFCL-v4 leaderboard** (large/cloud-tier calibration only, not small local models): Qwen3.7 Max leads at 0.750; Qwen3.5-27B at 0.685. https://llm-stats.com/benchmarks/bfcl-v4
- **PromptQuorum real-harness study** (Cline+Goose/MCP, 4 tool servers, ~3,000 graded calls): Llama 3.3 70B ~97%, Qwen3-Coder 30B ~96%(code)/91%(non-code), Gemma 4 27B ~95%, GLM-5.1 32B ~94%, Qwen3 32B ~93%. **Sub-7B models (Llama 3.2 1B/3B, Phi-3 Mini, Gemma 2 2B) explicitly reported to emit malformed tool calls past trivial single-step tasks** — no numeric score given because they're described as unreliable outright. https://www.promptquorum.com/power-local-llm/best-local-models-tool-calling-2026
- **TinyLLM (arXiv 2511.22138)**, an academic paper specifically about small models for agentic/tool tasks on edge devices, evaluated on BFCL: 1-3B models, even WITH hybrid SFT+RL/DPO fine-tuning, cap at **65.74% overall / 55.62% multi-turn accuracy**. This is the fine-tuned ceiling — out-of-the-box small models will likely score lower. https://arxiv.org/abs/2511.22138
- **A contradicting low-N claim** ("Qwen3-1.7B: 0.960 reliability, only model to nail all 3 hard prompts") surfaced only via search synthesis and was not traced to a checkable primary source — treat as unreliable given it conflicts with the two studies above.
- **Phi-4-mini (3.8B)** supports structured/native function calling out of the box per its own documentation-adjacent sources, runs at 300+ tok/s on an RTX 4090 (not 1080 Ti) and ~2.2GB at Q4 — an option worth a direct empirical test on Pascal given the VRAM headroom it would leave. https://localaimaster.com/models/phi-4-mini
- **Structural mitigation**: llama.cpp GBNF grammars can force syntactically valid JSON/tool-call structure independent of the model's own training, which is the single strongest lever for improving reliability on an underpowered model — though it does not fix semantic tool/argument SELECTION errors, and has known limits with PCRE-regex JSON schemas and premature token exhaustion. https://github.com/ggml-org/llama.cpp/blob/master/grammars/README.md , https://github.com/ggml-org/llama.cpp/issues/22314
- **Architectural fit**: because this project's planner only needs to select/parameterize a fixed, small set of C++ reflex modes (not open-ended multi-tool multi-turn planning), it sits closer to the "single-step tool call" case where even sub-7B models are reported viable — but should still be validated in-repo, not assumed from these external benchmarks.

### (d) Realistic tokens/s on a 1080-class GPU (directly sourced)

| Source | GPU | Model | Numbers |
|---|---|---|---|
| llama.cpp community scoreboard | GTX 1080 Ti | Llama-2 7B Q4_0 | pp512=1084-1138 tok/s, **tg128=61-62 tok/s** (best-case, raw bench tool, no real prompt/gen overhead) |
| llama.cpp community scoreboard | GTX 1080 (non-Ti) | Llama-2 7B Q4_0 | pp512=789-825 tok/s, tg128=45.75-47.50 tok/s |
| xda-developers hands-on | GTX 1080 (8GB, weaker than Ti) via Ollama | Qwen3-8B / Llama3.1-8B (Q4 default) | **eval 31.74 / 34.64 tok/s** (real generation, 4096 ctx — this is the more representative "real world" number) |
| X/Twitter user report (secondary) | 2× GTX 1080 Ti (22GB combined) | Qwen 3.6 27B | 14 tok/s at 65K context |
| AMD Radeon 780M iGPU, Vulkan | — | 7B Q4 / 3B Q4 | 12-20 tok/s / 30-50 tok/s |
| Modern 8-core laptop CPU | — | 7B Q4 | 3-7 tok/s (CPU is clearly the worst option here) |

Sources: https://github.com/ggml-org/llama.cpp/discussions/15013 , https://www.xda-developers.com/i-ran-local-llms-on-a-dead-gpu-and-the-results-surprised-me/ , https://x.com/rumgewieselt/status/2048504486398681303 , https://zenvanriel.com/ai-engineer-blog/local-ai-integrated-graphics-vulkan-offload/

There is a real, unresolved ~2x spread between the raw-bench-tool number (~60 tok/s) and the real-Ollama-generation number (~32-35 tok/s) for comparable 7-8B Q4 models on 1080-class GPUs — likely from differing context length, quant granularity (Q4_0 vs Q4_K_M), and Ollama wrapper overhead. **Plan latency using the lower, real-world number.**

### (e) CPU / AMD iGPU as VLM host

- **CPU-only**: 3-7 tok/s for a 7B Q4 model on a modern 8-core laptop CPU — viable only for a very infrequent/background VLM call, not a tight reflex loop.
- **AMD iGPU via llama.cpp Vulkan backend**: sourced numbers are for a Radeon 780M (RDNA3) — 12-20 tok/s (7B Q4) / 30-50 tok/s (3B Q4). This is a genuinely useful option to **fully free the 1080 Ti's 11GB for the planner alone**, at the cost of a slower VLM and an unverified match to whatever iGPU is actually in this rig (gap — identify the exact iGPU model and re-benchmark).
- One data point on vision models specifically via Vulkan (RX 580 Polaris, discrete not integrated, found via secondary search synthesis and not re-fetched): ~25 tok/s for a 4B vision model, ~15 tok/s for a 9B vision model — directionally useful but lower-confidence (V2/V3, not re-verified first-hand).

### VRAM / KV-cache arithmetic (rough — see gaps for caveats)

- 8B-class model, Q4_K_M: **~5.5-6.5GB weights** (secondary-blog rule of thumb, not derived from primary GGUF metadata — verify with actual `n_layer`/`n_embd`/`n_head_kv` before trusting)
- KV cache for ~9B-class models: roughly **+1-2GB going 8K→32K context** (~0.3-0.5GB per 8K tokens, rough extrapolation)
- KV-cache quantization (Q8_0/Q4_0) in llama.cpp **requires Flash Attention enabled** to actually be faster (otherwise dequant-per-step overhead can make it SLOWER than FP16); Q4_0 specifically can be up to 92% slower than FP16 at 64K context due to dequant overhead. This interacts badly with the Pascal FA long-context crash bug noted above — **keep context modest** if using quantized KV cache on this GPU. https://medium.com/rigel-computer-com/optimize-your-gpu-kv-cache-for-llama-cpp-opencode-co-13b6bc74f5ec , https://github.com/ggml-org/llama.cpp/discussions/20969

### Concrete stack options (see `recommendations` for full writeup)

1. **Option A (recommended default)**: MiniCPM-V-4.6 (~1.2B, <1.5GB) + Qwen3 4B (Q4_K_M, ~2.5-3GB) co-resident, always warm, GBNF-constrained planner output, shallow single-step tool schema. Combined ~4-4.5GB, huge headroom.
2. **Option B**: Add a periodic-strategic-tier swap to Qwen2.5-VL-7B (5.4GB confirmed) or Qwen3-VL-8B for hard/ambiguous frames — sequential only, swap latency unmeasured (gap).
3. **Option C**: Offload VLM entirely to AMD iGPU via Vulkan (frees all 11GB for an 8B planner with large KV-cache headroom) — iGPU model/benchmark unverified for this specific rig (gap).

Universal cautions: skip vLLM entirely; treat exllamav2 as unproven; keep context modest given the Pascal FA long-context bug; measure swap latency and actual scene-description accuracy in-repo before committing to any option as final.

