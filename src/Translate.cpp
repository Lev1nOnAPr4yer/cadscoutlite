#include "Translate.h"

namespace {

std::string fill(std::string text, std::initializer_list<std::string> args) {
    int n = 1;
    for (const std::string& a : args) {
        const std::string mark = "%" + std::to_string(n++);
        const size_t pos = text.find(mark);
        if (pos != std::string::npos) text.replace(pos, mark.size(), a);
    }
    return text;
}

}  // namespace

std::string tr8f(const char* english, std::initializer_list<std::string> args) { return fill(english, args); }

std::string plural8(long long n, const char* one, const char* many) { return fill(n == 1 ? one : many, {std::to_string(n)}); }
