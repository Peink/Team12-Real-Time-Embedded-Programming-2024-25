#pragma once

#include <chrono>
#include <initializer_list>

namespace fake_gpio {
enum class Failure { None, Open, Lookup, Request };
enum class Call { Open, Lookup, RequestLow, RequestHigh, Low, High, Release, Close };

void environment(const char* key, const char* value);
void failOn(Failure failure);
void failWrites(unsigned count);
bool waitCalls(unsigned count, std::chrono::milliseconds timeout);
void expectCalls(std::initializer_list<Call> expected);
}  // namespace fake_gpio
