#pragma once
#include <QString>
#include <initializer_list>
#include <string>

// Interface texts. CADscout Lite is English only: the texts are written in English in the code and these helpers only fill in
// numbers and names. (The app used to have a translation table; the calls stay so a language could be added back later.)
inline const char* tr8(const char* english) { return english; }
inline QString tx(const char* english) { return QString::fromUtf8(english); }

// Text with %1, %2, ... replaced by `args` (for the loader, which works with std::string).
std::string tr8f(const char* english, std::initializer_list<std::string> args);

// "%1 object" / "%1 objects" with the number filled in.
std::string plural8(long long n, const char* one, const char* many);
inline QString plural(long long n, const char* one, const char* many) { return QString::fromStdString(plural8(n, one, many)); }
