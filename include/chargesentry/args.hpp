// args.hpp - tiny "--key value" command-line parser (no iostreams).
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace cs {

class Args {
public:
    Args(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a.rfind("--", 0) == 0) {
                std::string key = a.substr(2);
                auto eq = key.find('=');
                if (eq != std::string::npos) {
                    kv_[key.substr(0, eq)] = key.substr(eq + 1);
                } else if (i + 1 < argc && std::strncmp(argv[i + 1], "--", 2) != 0) {
                    kv_[key] = argv[++i];
                } else {
                    kv_[key] = "1";
                }
            } else {
                positional_.push_back(a);
            }
        }
    }

    bool has(const char* k) const { return kv_.count(k) != 0; }
    std::string str(const char* k, const std::string& def) const {
        auto it = kv_.find(k);
        return it == kv_.end() ? def : it->second;
    }
    long num(const char* k, long def) const {
        auto it = kv_.find(k);
        if (it == kv_.end()) return def;
        char* end = nullptr;
        long v = std::strtol(it->second.c_str(), &end, 10);
        if (!end || *end != '\0') {
            std::fprintf(stderr, "invalid number for --%s: %s\n", k, it->second.c_str());
            std::exit(2);
        }
        return v;
    }
    double real(const char* k, double def) const {
        auto it = kv_.find(k);
        if (it == kv_.end()) return def;
        char* end = nullptr;
        double v = std::strtod(it->second.c_str(), &end);
        if (!end || *end != '\0') {
            std::fprintf(stderr, "invalid number for --%s: %s\n", k, it->second.c_str());
            std::exit(2);
        }
        return v;
    }
    const std::vector<std::string>& positional() const { return positional_; }

private:
    std::map<std::string, std::string> kv_;
    std::vector<std::string> positional_;
};

// Format tenths of a degree as "25.4".
inline const char* fmtTemp(char* buf, std::size_t cap, long x10) {
    long a = x10 < 0 ? -x10 : x10;
    std::snprintf(buf, cap, "%s%ld.%ld", x10 < 0 ? "-" : "", a / 10, a % 10);
    return buf;
}

}  // namespace cs
