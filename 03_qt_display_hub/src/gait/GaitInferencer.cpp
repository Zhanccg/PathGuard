#include "gait/GaitInferencer.h"
#include "pathguard/step_length.h"

#include <QFile>
#include <QFileInfo>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <limits>
#include <memory>
#include <vector>

#ifdef PATHGUARD_HAS_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#endif

namespace pathguard {
namespace {

constexpr double kPiD = 3.14159265358979323846;

struct Biquad {
    double b0{1.0}, b1{0.0}, b2{0.0}, a1{0.0}, a2{0.0};
};

struct BiquadState {
    double z0{0.0}, z1{0.0};
};

void designButterworth4(double fs, double fc, Biquad& s1, Biquad& s2) {
    const double K = std::tan(kPiD * fc / fs);
    auto make = [K](double Q) {
        Biquad b;
        const double norm = 1.0 / (1.0 + K / Q + K * K);
        b.b0 = K * K * norm;
        b.b1 = 2.0 * b.b0;
        b.b2 = b.b0;
        b.a1 = 2.0 * (K * K - 1.0) * norm;
        b.a2 = (1.0 - K / Q + K * K) * norm;
        return b;
    };
    s1 = make(0.541196100146197);
    s2 = make(1.306562964876377);
}

double applyBiquad(const Biquad& b, double x, BiquadState& st) {
    const double y = b.b0 * x + st.z0;
    st.z0 = b.b1 * x - b.a1 * y + st.z1;
    st.z1 = b.b2 * x - b.a2 * y;
    return y;
}

void initBiquadState(const Biquad& b, double anchor, BiquadState& st) {
    st.z0 = (b.b1 + b.b2 - b.a1 - b.a2) * anchor;
    st.z1 = (b.b2 - b.a2) * anchor;
}

std::array<double, 4> normalizeQuat(std::array<double, 4> q,
                                    const std::array<double, 4>* prev = nullptr) {
    double norm = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!std::isfinite(norm) || norm < 1e-6) {
        q = {1.0, 0.0, 0.0, 0.0};
    } else {
        for (double& v : q) v /= norm;
    }
    if (prev) {
        const double dot = (*prev)[0] * q[0] + (*prev)[1] * q[1] +
                           (*prev)[2] * q[2] + (*prev)[3] * q[3];
        if (dot < 0.0) {
            for (double& v : q) v = -v;
        }
    }
    return q;
}

std::array<double, 4> eulerDegToQuat(double rollDeg, double pitchDeg, double yawDeg) {
    const double hr = rollDeg * kPiD / 360.0;
    const double hp = pitchDeg * kPiD / 360.0;
    const double hy = yawDeg * kPiD / 360.0;
    const double cr = std::cos(hr), sr = std::sin(hr);
    const double cp = std::cos(hp), sp = std::sin(hp);
    const double cy = std::cos(hy), sy = std::sin(hy);
    return {
        cr * cp * cy + sr * sp * sy,
        sr * cp * cy - cr * sp * sy,
        cr * sp * cy + sr * cp * sy,
        cr * cp * sy - sr * sp * cy
    };
}

std::array<double, 6> alignSample(const std::array<double, 6>& raw6,
                                  const std::array<double, 4>& quat,
                                  bool useGravityAlignment) {
    if (!useGravityAlignment) {
        return {raw6[0], raw6[1], raw6[2],
                raw6[3] * kPiD / 180.0,
                raw6[4] * kPiD / 180.0,
                raw6[5] * kPiD / 180.0};
    }
    const double w = quat[0], x = quat[1], y = quat[2], z = quat[3];
    const double R[3][3] = {
        {1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - z * w), 2.0 * (x * z + y * w)},
        {2.0 * (x * y + z * w), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - x * w)},
        {2.0 * (x * z - y * w), 2.0 * (y * z + x * w), 1.0 - 2.0 * (x * x + y * y)}
    };
    const double yaw = std::atan2(R[1][0], R[0][0]);
    const double cy = std::cos(-yaw), sy = std::sin(-yaw);
    const double Rz[3][3] = {
        {cy, -sy, 0.0},
        {sy, cy, 0.0},
        {0.0, 0.0, 1.0}
    };
    double Rt[3][3]{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k)
                Rt[i][j] += Rz[i][k] * R[k][j];

    const double a[3] = {raw6[0], raw6[1], raw6[2]};
    const double g[3] = {raw6[3] * kPiD / 180.0,
                         raw6[4] * kPiD / 180.0,
                         raw6[5] * kPiD / 180.0};
    std::array<double, 6> out{};
    for (int i = 0; i < 3; ++i) {
        out[i] = Rt[i][0] * a[0] + Rt[i][1] * a[1] + Rt[i][2] * a[2];
        out[i + 3] = Rt[i][0] * g[0] + Rt[i][1] * g[1] + Rt[i][2] * g[2];
    }
    return out;
}

StepLengthWeights loadStepWeights(const QString& metaPath) {
    QFile file(QFileInfo(metaPath).absolutePath() + "/step_length.json");
    if (!file.exists()) return kDefaultStepWeights;
    if (file.open(QIODevice::ReadOnly)) {
        const auto obj = QJsonDocument::fromJson(file.readAll()).object();
        const auto w = obj.value("weights").toArray();
        if (obj.value("type").toString() == "waist_step_v1" && w.size() == 3) {
            const StepLengthWeights weights{w[0].toDouble(3), w[1].toDouble(3), w[2].toDouble(3)};
            if (std::all_of(weights.begin(), weights.end(), [](double v) { return std::abs(v) <= 2; }))
                return weights;
        }
    }
    qWarning() << "Invalid step length calibration, using defaults" << file.fileName();
    return kDefaultStepWeights;
}

}  // namespace

struct GaitInferencer::Impl {
    double target_hz{50.0};
    double dt_ms{20.0};
    int window_len{50};
    int stride_len{5};
    double step_prob_threshold{0.50};
    double min_step_interval_sec{0.26};
    double short_step_interval_sec{0.21};
    bool use_gravity_alignment{true};
    double causal_lowpass_hz{18.0};
    double max_gap_ms{200.0};
    double reboot_jump_ms{100.0};
    std::array<double, 6> channel_mean{0, 0, 1, 0, 0, 0};
    std::array<double, 6> channel_std{1, 1, 1, 1, 1, 1};

    // Streaming preprocessor state
    bool has_prev{false};
    double prev_ts{0.0};
    double next_grid_ts{0.0};
    double ema_raw_dt_ms{0.0};
    double sos_fs_hz{0.0};
    std::array<double, 6> prev_raw6{};
    std::array<double, 4> prev_quat{1, 0, 0, 0};
    Biquad bq1{}, bq2{};
    std::array<BiquadState, 6> st1_{}, st2_{};

    std::deque<std::array<double, 6>> feat_buf;
    std::deque<double> ts_buf;
    int frames_since_update{0};
    uint32_t total_steps{0};
    double last_step_ts_ms{-1e12};
    double last_forward_ms{-1e12};
    StepLengthWeights step_weights{kDefaultStepWeights};
    bool stream_valid{false};
    GaitModelOutput last_output{};

#ifdef PATHGUARD_HAS_ONNXRUNTIME
    std::unique_ptr<Ort::Env> env;
    std::unique_ptr<Ort::Session> session;
    std::unique_ptr<Ort::MemoryInfo> mem_info;
#endif

    void resetStreamState() {
        has_prev = false;
        prev_ts = 0.0;
        next_grid_ts = 0.0;
        ema_raw_dt_ms = 0.0;
        sos_fs_hz = 0.0;
        prev_raw6.fill(0.0);
        prev_quat = {1.0, 0.0, 0.0, 0.0};
    }

    void clearWindow() {
        feat_buf.clear();
        ts_buf.clear();
        frames_since_update = stride_len - 1;
        last_step_ts_ms = -1e12;
        last_forward_ms = -1e12;
        stream_valid = false;
    }

    void resetAll() {
        resetStreamState();
        clearWindow();
        total_steps = 0;
        last_output = GaitModelOutput{};
        last_output.activity = GaitActivity::Unknown;
        last_output.stream_valid = false;
    }

    void ensureAntialiasFilter(double raw_dt_ms,
                               const std::array<double, 6>& anchor_raw6) {
        if (causal_lowpass_hz <= 0.0) return;
        if (ema_raw_dt_ms <= 0.0) ema_raw_dt_ms = raw_dt_ms;
        else ema_raw_dt_ms = 0.85 * ema_raw_dt_ms + 0.15 * raw_dt_ms;

        const double est_fs = 1000.0 / std::max(1.0, ema_raw_dt_ms);
        const double quant_fs = std::max(20.0, std::round(est_fs / 5.0) * 5.0);
        if (sos_fs_hz > 0.0 && std::abs(quant_fs - sos_fs_hz) <= 0.25 * sos_fs_hz)
            return;

        const double nyq = 0.5 * quant_fs;
        const double fc = std::min({causal_lowpass_hz, 0.45 * target_hz, 0.45 * quant_fs});
        if (fc > 0.0 && fc < nyq * 0.95) {
            designButterworth4(quant_fs, fc, bq1, bq2);
            for (int c = 0; c < 6; ++c) {
                initBiquadState(bq1, anchor_raw6[c], st1_[c]);
                initBiquadState(bq2, anchor_raw6[c], st2_[c]);
            }
            sos_fs_hz = quant_fs;
        } else {
            sos_fs_hz = quant_fs;
        }
    }

    std::array<double, 6> filterRawSample(const std::array<double, 6>& raw6,
                                          double raw_dt_ms) {
        ensureAntialiasFilter(raw_dt_ms, prev_raw6);
        if (sos_fs_hz <= 0.0) return raw6;
        std::array<double, 6> out{};
        for (int c = 0; c < 6; ++c) {
            const double y1 = applyBiquad(bq1, raw6[c], st1_[c]);
            out[c] = applyBiquad(bq2, y1, st2_[c]);
        }
        return out;
    }

    bool runInference(double now_ms, GaitModelOutput& out) {
#ifdef PATHGUARD_HAS_ONNXRUNTIME
        if (!session || static_cast<int>(feat_buf.size()) < window_len) return false;
        std::vector<float> input(static_cast<size_t>(6 * window_len));
        const int start = static_cast<int>(feat_buf.size()) - window_len;
        for (int t = 0; t < window_len; ++t) {
            const auto& f = feat_buf[static_cast<size_t>(start + t)];
            for (int c = 0; c < 6; ++c) {
                const double v = (f[c] - channel_mean[c]) /
                                 std::max(1e-6, channel_std[c]);
                input[static_cast<size_t>(c * window_len + t)] = static_cast<float>(v);
            }
        }
        const std::array<int64_t, 3> shape{1, 6, window_len};
        Ort::Value input_tensor = Ort::Value::CreateTensor<float>(
            *mem_info, input.data(), input.size(),
            shape.data(), shape.size());
        const char* input_names[] = {"imu_window"};
        const char* output_names[] = {"activity_logits", "step_event_logit"};
        auto outputs = session->Run(Ort::RunOptions{nullptr},
                                    input_names, &input_tensor, 1,
                                    output_names, 2);
        if (outputs.size() < 2) return false;
        const float* act = outputs[0].GetTensorMutableData<float>();
        const float* step = outputs[1].GetTensorMutableData<float>();
        float max_logit = act[0];
        int act_id = 0;
        for (int i = 1; i < 7; ++i) {
            if (act[i] > max_logit) { max_logit = act[i]; act_id = i; }
        }
        double sum = 0.0;
        double probs[7]{};
        for (int i = 0; i < 7; ++i) {
            probs[i] = std::exp(static_cast<double>(act[i] - max_logit));
            sum += probs[i];
        }
        const double confidence = sum > 1e-12 ? probs[act_id] / sum : 0.0;
        const double step_logit = std::max(-30.0, std::min(30.0, static_cast<double>(step[0])));
        const double step_prob = 1.0 / (1.0 + std::exp(-step_logit));
        const GaitActivity activity = static_cast<GaitActivity>(act_id);

        const double min_gap_ms =
            (activity == GaitActivity::ShortStep ? short_step_interval_sec
                                                 : min_step_interval_sec) * 1000.0;
        bool step_event = false;
        if (activity != GaitActivity::Stop && activity != GaitActivity::Shake &&
            step_prob >= step_prob_threshold &&
            (now_ms - last_step_ts_ms) >= min_gap_ms) {
            step_event = true;
            ++total_steps;
            last_step_ts_ms = now_ms;
        }
        out = GaitModelOutput{};
        out.timestamp_ms = static_cast<uint64_t>(std::llround(now_ms));
        out.activity = activity;
        out.step_event = step_event;
        out.model_total_steps = total_steps;
        out.confidence = confidence;
        out.step_prob = step_prob;
        if (stepLengthPrior(activity) == 0.0) {
            last_forward_ms = -1e12;
        } else if (step_event) {
            out.estimated_step_length_m = predictStepLength(
                feat_buf, activity, now_ms - last_forward_ms, target_hz, step_weights);
            last_forward_ms = now_ms;
        }
        out.stream_valid = true;
        stream_valid = true;
        last_output = out;
        return true;
#else
        (void)now_ms;
        (void)out;
        return false;
#endif
    }

    bool pushSample(double grid_ts, const std::array<double, 6>& feat,
                    GaitModelOutput& out) {
        feat_buf.push_back(feat);
        ts_buf.push_back(grid_ts);
        while (static_cast<int>(feat_buf.size()) > window_len) {
            feat_buf.pop_front();
            ts_buf.pop_front();
        }
        if (static_cast<int>(feat_buf.size()) < window_len) {
            stream_valid = false;
            return false;
        }
        ++frames_since_update;
        if (frames_since_update < stride_len) {
            return false;
        }
        frames_since_update = 0;
        return runInference(grid_ts, out);
    }

    void emitAligned(double grid_ts, const std::array<double, 6>& raw6,
                     const std::array<double, 4>& quat,
                     std::vector<std::pair<double, std::array<double, 6>>>& emitted) const {
        emitted.emplace_back(grid_ts, alignSample(raw6, quat, use_gravity_alignment));
    }

    bool loadMeta(const QString& metaPath) {
        QFile f(metaPath);
        if (!f.open(QIODevice::ReadOnly)) return false;
        const auto doc = QJsonDocument::fromJson(f.readAll());
        if (!doc.isObject()) return false;
        const auto o = doc.object();
        target_hz = o.value("target_hz").toDouble(50.0);
        window_len = o.value("window_len").toInt(50);
        stride_len = o.value("stride_len").toInt(5);
        step_prob_threshold = o.value("step_prob_threshold").toDouble(0.50);
        min_step_interval_sec = o.value("min_step_interval_sec").toDouble(0.26);
        short_step_interval_sec = o.value("short_step_interval_sec").toDouble(0.21);
        use_gravity_alignment = o.value("use_gravity_alignment").toBool(true);
        causal_lowpass_hz = o.value("causal_lowpass_hz").toDouble(18.0);
        max_gap_ms = o.value("max_interp_gap_ms").toDouble(200.0);
        reboot_jump_ms = o.value("reboot_jump_ms").toDouble(100.0);
        dt_ms = 1000.0 / std::max(1.0, target_hz);
        const auto mean = o.value("channel_mean").toArray();
        const auto stdv = o.value("channel_std").toArray();
        if (mean.size() == 6 && stdv.size() == 6) {
            for (int i = 0; i < 6; ++i) {
                channel_mean[i] = mean[i].toDouble();
                channel_std[i] = std::max(1e-6, stdv[i].toDouble());
            }
        }
        return true;
    }

    bool load(const QString& modelPath, const QString& metaPath) {
        loadMeta(metaPath);
        step_weights = loadStepWeights(metaPath);
        resetAll();
#ifdef PATHGUARD_HAS_ONNXRUNTIME
        QFile modelFile(modelPath);
        if (!modelFile.exists()) return false;
        try {
            env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "PathGuardGait");
            Ort::SessionOptions opts;
            opts.SetIntraOpNumThreads(1);
            opts.SetInterOpNumThreads(1);
            opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
#ifdef _WIN32
            session = std::make_unique<Ort::Session>(*env, modelPath.toStdWString().c_str(), opts);
#else
            session = std::make_unique<Ort::Session>(*env, modelPath.toUtf8().constData(), opts);
#endif
            mem_info = std::make_unique<Ort::MemoryInfo>(
                Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault));
            return true;
        } catch (const std::exception&) {
            env.reset();
            session.reset();
            mem_info.reset();
            return false;
        }
#else
        (void)modelPath;
        return false;
#endif
    }

    bool processFrame(const ImuSample& imu, GaitModelOutput& out) {
        out = GaitModelOutput{};
        out.model_total_steps = total_steps;
        out.activity = GaitActivity::Unknown;
        out.stream_valid = false;
        out.step_event = false;

        const double ts = static_cast<double>(imu.timestamp_ms);
        const std::array<double, 6> raw6{
            imu.ax_g, imu.ay_g, imu.az_g,
            imu.gx_deg_s, imu.gy_deg_s, imu.gz_deg_s
        };
        for (double v : raw6) {
            if (!std::isfinite(v)) return false;
        }
        std::array<double, 4> q_raw{imu.q0, imu.q1, imu.q2, imu.q3};
        const double qnorm = std::sqrt(q_raw[0] * q_raw[0] + q_raw[1] * q_raw[1] +
                                        q_raw[2] * q_raw[2] + q_raw[3] * q_raw[3]);
        if (!std::isfinite(qnorm) || qnorm < 1e-6)
            q_raw = eulerDegToQuat(imu.roll_deg, imu.pitch_deg, imu.yaw_deg);

        auto anchorFresh = [&](double t, const std::array<double, 6>& r,
                               const std::array<double, 4>& q) {
            has_prev = true;
            prev_ts = t;
            prev_raw6 = r;
            prev_quat = normalizeQuat(q, nullptr);
            next_grid_ts = t + dt_ms;
            const auto aligned = alignSample(r, prev_quat, use_gravity_alignment);
            return pushSample(t, aligned, out);
        };

        if (!has_prev) {
            anchorFresh(ts, raw6, q_raw);
            return true;
        }
        if (ts < prev_ts - reboot_jump_ms) {
            resetStreamState();
            clearWindow();
            anchorFresh(ts, raw6, q_raw);
            return true;
        }
        if (ts <= prev_ts) {
            return true;
        }
        const double span = ts - prev_ts;
        if (span > max_gap_ms) {
            resetStreamState();
            clearWindow();
            anchorFresh(ts, raw6, q_raw);
            return true;
        }

        const std::array<double, 4> quat = normalizeQuat(q_raw, &prev_quat);
        const std::array<double, 6> filt = filterRawSample(raw6, span);
        bool inferred = false;
        while (next_grid_ts <= ts + 1e-6) {
            const double alpha = std::max(0.0, std::min(1.0, (next_grid_ts - prev_ts) / span));
            std::array<double, 6> raw_i{};
            for (int c = 0; c < 6; ++c)
                raw_i[c] = (1.0 - alpha) * prev_raw6[c] + alpha * filt[c];
            std::array<double, 4> quat_i{};
            for (int k = 0; k < 4; ++k)
                quat_i[k] = (1.0 - alpha) * prev_quat[k] + alpha * quat[k];
            quat_i = normalizeQuat(quat_i, &prev_quat);
            const auto aligned = alignSample(raw_i, quat_i, use_gravity_alignment);
            GaitModelOutput tmp;
            if (pushSample(next_grid_ts, aligned, tmp)) {
                // An interpolated batch can contain a step followed by an idle window.
                if (!out.step_event || tmp.step_event) out = tmp;
                inferred = true;
            }
            next_grid_ts += dt_ms;
        }
        prev_ts = ts;
        prev_raw6 = filt;
        prev_quat = quat;

        if (!inferred) {
            if (stream_valid && last_output.stream_valid) {
                out = last_output;
                out.step_event = false;
                out.estimated_step_length_m = 0.0;
            } else {
                out.activity = GaitActivity::Unknown;
                out.stream_valid = false;
                out.step_event = false;
                out.model_total_steps = total_steps;
            }
        }
        return true;
    }
};

GaitInferencer::GaitInferencer() = default;

GaitInferencer::~GaitInferencer() { delete impl_; }

bool GaitInferencer::load(const QString& modelPath, const QString& metaPath) {
    delete impl_;
    impl_ = new Impl();
    ready_ = impl_->load(modelPath, metaPath);
    return ready_;
}

void GaitInferencer::reset() {
    if (impl_) impl_->resetAll();
}

StepLengthWeights GaitInferencer::stepWeights() const {
    return impl_ ? impl_->step_weights : kDefaultStepWeights;
}

bool GaitInferencer::processFrame(const ImuSample& imu, GaitModelOutput& out) {
    if (!impl_ || !ready_) return false;
    return impl_->processFrame(imu, out);
}

}  // namespace pathguard
