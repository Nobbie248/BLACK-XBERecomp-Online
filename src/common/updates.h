#pragma once
#include <string>

namespace updates {
struct Review {
    std::string tag, notes;
    bool ready=false;
};
const char* label(bool confirm);
bool reviewing();
Review details();
void closeReview(bool download=false);
}
