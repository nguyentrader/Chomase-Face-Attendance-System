#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace face_s3 {

static constexpr int EMBEDDING_DIM = 512;
static constexpr float DEFAULT_INT8_THRESHOLD = 0.3830f;
static constexpr float TIE_EPS = 1e-7f;
static constexpr const char *UNKNOWN_TEXT = "Khong co trong danh sach";

struct PersonEntry {
    std::string name;
    float embedding[EMBEDDING_DIM];  // L2-normalized template
};

struct MatchDecision {
    bool recognized;
    std::string label;  // Person name or UNKNOWN_TEXT
    float score;
    float second_score;
    const char *reason;  // "" | "empty_gallery" | "invalid_embedding" | "tie" | "below_threshold"
};

inline bool l2_normalize_vec(const float *in_vec, float *out_vec, int dim = EMBEDDING_DIM) {
    double sum_sq = 0.0;
    for (int i = 0; i < dim; ++i) {
        if (!std::isfinite(in_vec[i])) {
            return false;
        }
        sum_sq += static_cast<double>(in_vec[i]) * static_cast<double>(in_vec[i]);
    }
    double norm = std::sqrt(sum_sq);
    if (norm <= 1e-12) {
        return false;
    }
    float inv = static_cast<float>(1.0 / norm);
    for (int i = 0; i < dim; ++i) {
        out_vec[i] = in_vec[i] * inv;
    }
    return true;
}

inline bool dequantize_and_normalize_int8(
    const int8_t *q_out, float *out_norm, int output_exponent = -5, int dim = EMBEDDING_DIM
) {
    const float scale = std::ldexp(1.0f, output_exponent);  // 2^-5 = 0.03125f
    float tmp[EMBEDDING_DIM];
    for (int i = 0; i < dim; ++i) {
        tmp[i] = static_cast<float>(q_out[i]) * scale;
    }
    return l2_normalize_vec(tmp, out_norm, dim);
}

class FaceGallery {
public:
    std::vector<PersonEntry> entries;

    void clear() { entries.clear(); }

    size_t size() const { return entries.size(); }

    // Upsert person from a single or averaged L2-normalized embedding.
    bool upsert(const std::string &name, const float *raw_embedding) {
        float norm_emb[EMBEDDING_DIM];
        if (!l2_normalize_vec(raw_embedding, norm_emb)) {
            return false;
        }
        for (auto &e : entries) {
            if (e.name == name) {
                std::memcpy(e.embedding, norm_emb, sizeof(norm_emb));
                return true;
            }
        }
        PersonEntry entry;
        entry.name = name;
        std::memcpy(entry.embedding, norm_emb, sizeof(norm_emb));
        entries.push_back(std::move(entry));
        return true;
    }

    // Enroll from multiple L2-normalized embeddings (mean then L2-normalize).
    bool enroll_multi(const std::string &name, const std::vector<std::vector<float>> &embs) {
        if (embs.empty()) return false;
        float acc[EMBEDDING_DIM] = {0.0f};
        int valid = 0;
        for (const auto &v : embs) {
            if (static_cast<int>(v.size()) != EMBEDDING_DIM) continue;
            float n[EMBEDDING_DIM];
            if (!l2_normalize_vec(v.data(), n)) continue;
            for (int i = 0; i < EMBEDDING_DIM; ++i) acc[i] += n[i];
            ++valid;
        }
        if (valid == 0) return false;
        for (int i = 0; i < EMBEDDING_DIM; ++i) acc[i] /= static_cast<float>(valid);
        return upsert(name, acc);
    }

    bool remove(const std::string &name) {
        for (auto it = entries.begin(); it != entries.end(); ++it) {
            if (it->name == name) {
                entries.erase(it);
                return true;
            }
        }
        return false;
    }

    MatchDecision match(const float *query_raw, float threshold = DEFAULT_INT8_THRESHOLD) const {
        if (entries.empty()) {
            return {false, UNKNOWN_TEXT, -1.0f, -1.0f, "empty_gallery"};
        }
        float q[EMBEDDING_DIM];
        if (!l2_normalize_vec(query_raw, q)) {
            return {false, UNKNOWN_TEXT, -1.0f, -1.0f, "invalid_embedding"};
        }

        int best_idx = -1;
        float best_score = -2.0f;
        float second_score = -2.0f;

        for (size_t i = 0; i < entries.size(); ++i) {
            double dot = 0.0;
            const float *t = entries[i].embedding;
            for (int d = 0; d < EMBEDDING_DIM; ++d) {
                dot += static_cast<double>(q[d]) * static_cast<double>(t[d]);
            }
            float s = static_cast<float>(dot);
            if (s > best_score) {
                second_score = best_score;
                best_score = s;
                best_idx = static_cast<int>(i);
            } else if (s > second_score) {
                second_score = s;
            }
        }

        if (entries.size() > 1 && std::fabs(best_score - second_score) <= TIE_EPS) {
            return {false, UNKNOWN_TEXT, best_score, second_score, "tie"};
        }
        if (best_score < threshold) {
            return {false, UNKNOWN_TEXT, best_score, second_score, "below_threshold"};
        }
        return {true, entries[best_idx].name, best_score, second_score, ""};
    }

    // Simple binary persistence on SPIFFS (/spiffs/face_db.bin)
    // Format: [uint32 magic 'FDB1'][uint32 count] followed by count * ([uint16 name_len][name bytes][512 float32])
    bool save_binary(const char *path) const {
        FILE *f = std::fopen(path, "wb");
        if (!f) return false;
        const uint32_t magic = 0x31424446u;  // 'FDB1'
        const uint32_t count = static_cast<uint32_t>(entries.size());
        std::fwrite(&magic, sizeof(magic), 1, f);
        std::fwrite(&count, sizeof(count), 1, f);
        for (const auto &e : entries) {
            uint16_t nlen = static_cast<uint16_t>(e.name.size());
            std::fwrite(&nlen, sizeof(nlen), 1, f);
            std::fwrite(e.name.data(), 1, nlen, f);
            std::fwrite(e.embedding, sizeof(float), EMBEDDING_DIM, f);
        }
        std::fclose(f);
        return true;
    }

    bool load_binary(const char *path) {
        FILE *f = std::fopen(path, "rb");
        if (!f) return false;
        uint32_t magic = 0, count = 0;
        if (std::fread(&magic, sizeof(magic), 1, f) != 1 || magic != 0x31424446u ||
            std::fread(&count, sizeof(count), 1, f) != 1 || count > 500) {
            std::fclose(f);
            return false;
        }
        entries.clear();
        for (uint32_t i = 0; i < count; ++i) {
            uint16_t nlen = 0;
            if (std::fread(&nlen, sizeof(nlen), 1, f) != 1 || nlen == 0 || nlen > 128) {
                std::fclose(f);
                return false;
            }
            PersonEntry e;
            e.name.resize(nlen);
            if (std::fread(&e.name[0], 1, nlen, f) != nlen ||
                std::fread(e.embedding, sizeof(float), EMBEDDING_DIM, f) != EMBEDDING_DIM) {
                std::fclose(f);
                return false;
            }
            entries.push_back(std::move(e));
        }
        std::fclose(f);
        return true;
    }
};

// System-Level TinyML optimization: INT8 Quantized Gallery (scale = 1/127).
// Reduces per-person gallery storage by 4x (or 16x when combined with 128-dim Student: 128 B/person)
// and computes cosine similarity via pure int32 dot products.
template <int DIM = EMBEDDING_DIM>
class FaceGalleryInt8 {
public:
    struct Entry {
        std::string name;
        int8_t q_emb[DIM];
        float norm_f;  // exact L2 norm of quantized vector for accurate cosine division
    };

    std::vector<Entry> entries;

    static void quantize_unit_vec(const float *unit_vec, int8_t *q_out, float &norm_out) {
        int32_t sum_sq = 0;
        for (int i = 0; i < DIM; ++i) {
            int q = static_cast<int>(std::lroundf(unit_vec[i] * 127.0f));
            if (q < -127) q = -127;
            if (q > 127) q = 127;
            q_out[i] = static_cast<int8_t>(q);
            sum_sq += q * q;
        }
        norm_out = std::sqrt(static_cast<float>(sum_sq));
    }

    bool upsert(const std::string &name, const float *raw_embedding) {
        float unit[DIM];
        if (!l2_normalize_vec(raw_embedding, unit, DIM)) return false;
        Entry e;
        e.name = name;
        quantize_unit_vec(unit, e.q_emb, e.norm_f);
        if (e.norm_f <= 1e-6f) return false;
        for (auto &cur : entries) {
            if (cur.name == name) {
                cur = std::move(e);
                return true;
            }
        }
        entries.push_back(std::move(e));
        return true;
    }

    MatchDecision match(const float *query_raw, float threshold = DEFAULT_INT8_THRESHOLD) const {
        if (entries.empty()) {
            return {false, UNKNOWN_TEXT, -1.0f, -1.0f, "empty_gallery"};
        }
        float unit_q[DIM];
        if (!l2_normalize_vec(query_raw, unit_q, DIM)) {
            return {false, UNKNOWN_TEXT, -1.0f, -1.0f, "invalid_embedding"};
        }
        int8_t q_vec[DIM];
        float q_norm = 0.0f;
        quantize_unit_vec(unit_q, q_vec, q_norm);
        if (q_norm <= 1e-6f) {
            return {false, UNKNOWN_TEXT, -1.0f, -1.0f, "invalid_embedding"};
        }

        int best_idx = -1;
        float best_score = -2.0f;
        float second_score = -2.0f;

        for (size_t i = 0; i < entries.size(); ++i) {
            int32_t dot_i32 = 0;
            const int8_t *t = entries[i].q_emb;
            for (int d = 0; d < DIM; ++d) {
                dot_i32 += static_cast<int32_t>(q_vec[d]) * static_cast<int32_t>(t[d]);
            }
            float s = static_cast<float>(dot_i32) / (q_norm * entries[i].norm_f);
            if (s > best_score) {
                second_score = best_score;
                best_score = s;
                best_idx = static_cast<int>(i);
            } else if (s > second_score) {
                second_score = s;
            }
        }

        if (entries.size() > 1 && std::fabs(best_score - second_score) <= TIE_EPS) {
            return {false, UNKNOWN_TEXT, best_score, second_score, "tie"};
        }
        if (best_score < threshold) {
            return {false, UNKNOWN_TEXT, best_score, second_score, "below_threshold"};
        }
        return {true, entries[best_idx].name, best_score, second_score, ""};
    }
};

}  // namespace face_s3
