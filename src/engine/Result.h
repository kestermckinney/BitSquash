#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <variant>

namespace bs {

struct Error {
    int code = 0;
    std::string message;

    Error() = default;
    Error(int c, std::string m) : code(c), message(std::move(m)) {}
};

template <typename T>
class Result {
public:
    Result(T value) : value_(std::move(value)) {}
    Result(Error error) : value_(std::move(error)) {}

    bool ok() const { return std::holds_alternative<T>(value_); }
    explicit operator bool() const { return ok(); }

    T& value() { return std::get<T>(value_); }
    const T& value() const { return std::get<T>(value_); }
    Error& error() { return std::get<Error>(value_); }
    const Error& error() const { return std::get<Error>(value_); }

private:
    std::variant<T, Error> value_;
};

// Status is a Result with no payload: ok() means success.
struct Status {
    bool success = true;
    Error error;
    std::string warning; // Set on success when something was left out.

    static Status ok() { return Status{}; }
    static Status failure(int code, std::string message) {
        return Status{false, Error{code, std::move(message)}, {}};
    }

    explicit operator bool() const { return success; }
};

inline Status failure(int code, std::string message) {
    return Status::failure(code, std::move(message));
}

} // namespace bs
