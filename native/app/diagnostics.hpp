#pragma once
#include <nlohmann/json.hpp>
#include <string>

namespace mimo {

class Diagnostics {
public:
    Diagnostics();
    void trace(const std::string& event, const nlohmann::json& fields = nlohmann::json::object());
    const std::string& log_path() const { return log_path_; }

private:
    std::string dir_;
    std::string log_path_;
    void rotate_if_needed();
};

} // namespace mimo
