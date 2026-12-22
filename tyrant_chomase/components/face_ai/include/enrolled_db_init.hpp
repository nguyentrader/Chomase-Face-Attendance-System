#pragma once

// Preloaded face gallery (kept empty for privacy before publishing to GitHub).
// Enroll employees directly via Web Dashboard (Camera / Photo Upload / Batch Folder)
// or Serial CLI (`enroll <ID>|<Name>|<Dept>`) without retraining the AI model.
#include "face_db_flash.hpp"

namespace face_s3 {

struct PreloadedPerson {
    const char *name;
    float embedding[EMBEDDING_DIM];
};

static constexpr int PRELOADED_COUNT = 0;
static const PreloadedPerson PRELOADED_PEOPLE[1] = {
    {"", {0.0f}},
};

inline void load_preloaded_people(FaceGallery &gallery) {
    for (int i = 0; i < PRELOADED_COUNT; ++i) {
        gallery.upsert(PRELOADED_PEOPLE[i].name, PRELOADED_PEOPLE[i].embedding);
    }
}

}  // namespace face_s3
