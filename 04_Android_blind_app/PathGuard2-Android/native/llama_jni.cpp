// PathGuard2 本地推理 JNI：Qwen2.5-1.5B Q4_K_M GGUF，CPU 推理，贪心解码，KV 前缀缓存复用。
#include <jni.h>
#include <android/log.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "llama.h"

#define LOG_TAG "PathGuard2Llama"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace {

struct Engine {
    llama_model *model = nullptr;
    llama_context *ctx = nullptr;
    const llama_vocab *vocab = nullptr;
    // 当前 KV cache 中按顺序缓存的 token（序列 0），用于下一轮复用前缀
    std::vector<llama_token> kv_tokens;
    int n_ctx = 1024;
};

static void decode_batch(llama_context *ctx, llama_batch &batch) {
    if (llama_decode(ctx, batch) != 0) {
        LOGE("llama_decode failed (n_tokens=%d)", batch.n_tokens);
    }
}

static std::string token_piece(const llama_vocab *vocab, llama_token token) {
    char buf[256];
    int n = llama_token_to_piece(vocab, token, buf, (int) sizeof(buf), 0, false);
    if (n <= 0) return std::string();
    if (n > (int) sizeof(buf)) n = (int) sizeof(buf);
    return std::string(buf, (size_t) n);
}

} // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_com_pathguard2_app_LlamaEngine_nativeLoad(JNIEnv *env, jclass, jstring modelPath, jint nCtx, jint nThreads) {
    const char *path = env->GetStringUTFChars(modelPath, nullptr);
    if (!path) return 0;

    llama_backend_init();

    llama_model_params mparams = llama_model_default_params();
    mparams.n_gpu_layers = 0;
    llama_model *model = llama_model_load_from_file(path, mparams);
    env->ReleaseStringUTFChars(modelPath, path);
    if (!model) {
        LOGE("load model failed");
        return 0;
    }

    llama_context_params cparams = llama_context_default_params();
    cparams.n_ctx = (uint32_t) std::max(512, (int) nCtx);
    cparams.n_batch = (uint32_t) std::min(1024, (int) cparams.n_ctx);
    cparams.n_ubatch = (uint32_t) std::min(512, (int) cparams.n_batch);
    cparams.n_seq_max = 1;
    cparams.n_threads = std::max(1, (int) nThreads);
    cparams.n_threads_batch = std::max(1, (int) nThreads);

    llama_context *ctx = llama_init_from_model(model, cparams);
    if (!ctx) {
        LOGE("create context failed");
        llama_model_free(model);
        return 0;
    }

    Engine *e = new Engine();
    e->model = model;
    e->ctx = ctx;
    e->vocab = llama_model_get_vocab(model);
    e->n_ctx = (int) llama_n_ctx(ctx);
    LOGI("model loaded: n_ctx=%d threads=%d", e->n_ctx, (int) nThreads);
    return (jlong) (intptr_t) e;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_pathguard2_app_LlamaEngine_nativeGenerate(JNIEnv *env, jclass, jlong handle, jstring prompt, jint maxTokens) {
    Engine *e = (Engine *) (intptr_t) handle;
    if (!e || !e->ctx) return env->NewStringUTF("");

    const char *prompt_c = env->GetStringUTFChars(prompt, nullptr);
    if (!prompt_c) return env->NewStringUTF("");
    const std::string prompt_s(prompt_c);
    env->ReleaseStringUTFChars(prompt, prompt_c);

    // 1) tokenize（特殊 token 需要解析：<|im_start|> 等）
    int n_tok = -llama_tokenize(e->vocab, prompt_s.c_str(), (int32_t) prompt_s.size(),
                                nullptr, 0, true, true);
    if (n_tok <= 0) return env->NewStringUTF("");
    std::vector<llama_token> toks((size_t) n_tok);
    if (llama_tokenize(e->vocab, prompt_s.c_str(), (int32_t) prompt_s.size(),
                       toks.data(), n_tok, true, true) < 0) {
        return env->NewStringUTF("");
    }

    // 限制输入长度（留出输出空间）
    int maxOut = std::max(16, (int) maxTokens);
    int maxPrompt = e->n_ctx - maxOut - 4;
    if ((int) toks.size() > maxPrompt && maxPrompt > 16) {
        toks.resize((size_t) maxPrompt);
    }
    if ((int) toks.size() < 1) return env->NewStringUTF("");

    // 2) 计算与上一轮 KV cache 的公共前缀
    size_t common = 0;
    while (common < toks.size() && common < e->kv_tokens.size()
           && toks[common] == e->kv_tokens[common]) {
        ++common;
    }
    if (common >= toks.size()) common = toks.size() - 1; // 至少重解码最后一个 token 以拿到 logits
    llama_memory_t mem = llama_get_memory(e->ctx);
    if (common == 0) {
        llama_memory_clear(mem, true);
    } else {
        llama_memory_seq_rm(mem, 0, (llama_pos) common, -1);
    }
    e->kv_tokens.resize(common);

    // 3) 预填充剩余 prompt tokens（显式 pos）
    int n_new = (int) toks.size() - (int) common;
    llama_batch batch = llama_batch_init(n_new, 0, 1);
    batch.n_tokens = n_new;
    for (int i = 0; i < n_new; ++i) {
        batch.token[i] = toks[common + (size_t) i];
        batch.pos[i] = (llama_pos) (common + (size_t) i);
        batch.n_seq_id[i] = 1;
        batch.seq_id[i][0] = 0;
        batch.logits[i] = (i == n_new - 1) ? 1 : 0;
    }
    int rc = llama_decode(e->ctx, batch);
    llama_batch_free(batch);
    if (rc != 0) {
        LOGE("prompt decode failed rc=%d", rc);
        return env->NewStringUTF("");
    }
    e->kv_tokens.insert(e->kv_tokens.end(), toks.begin() + (long) common, toks.end());

    // 4) 贪心生成
    const int n_vocab = llama_vocab_n_tokens(e->vocab);
    const llama_token eos = llama_vocab_eos(e->vocab);
    std::string out;
    int pos = (int) toks.size();
    llama_batch gen = llama_batch_init(1, 0, 1);
    gen.n_tokens = 1;
    gen.n_seq_id[0] = 1;
    gen.seq_id[0][0] = 0;
    gen.logits[0] = 1;

    for (int step = 0; step < maxOut; ++step) {
        const float *logits = llama_get_logits_ith(e->ctx, -1);
        if (!logits) break;
        llama_token best = 0;
        float best_v = logits[0];
        for (int i = 1; i < n_vocab; ++i) {
            if (logits[i] > best_v) {
                best_v = logits[i];
                best = i;
            }
        }
        if (best == eos || llama_vocab_is_eog(e->vocab, best)) break;
        std::string piece = token_piece(e->vocab, best);
        out += piece;

        gen.token[0] = best;
        gen.pos[0] = (llama_pos) pos;
        if (llama_decode(e->ctx, gen) != 0) break;
        e->kv_tokens.push_back(best);
        ++pos;
    }
    llama_batch_free(gen);

    // 去掉首尾空白
    size_t a = out.find_first_not_of(" \t\r\n");
    size_t b = out.find_last_not_of(" \t\r\n");
    std::string trimmed = (a == std::string::npos) ? std::string() : out.substr(a, b - a + 1);
    return env->NewStringUTF(trimmed.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_pathguard2_app_LlamaEngine_nativeFree(JNIEnv *, jclass, jlong handle) {
    Engine *e = (Engine *) (intptr_t) handle;
    if (!e) return;
    if (e->ctx) llama_free(e->ctx);
    if (e->model) llama_model_free(e->model);
    delete e;
}
