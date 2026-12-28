#pragma once

#include "core/Types.hpp"

#include <string>

namespace mcmind {

class IntentClassifier {
public:
    static UserIntent classify(const std::string& user_message);
};

} // namespace mcmind
