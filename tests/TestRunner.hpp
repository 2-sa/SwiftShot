#pragma once

#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace swiftshot::test {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& Registry() {
    static std::vector<TestCase> cases;
    return cases;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) {
        Registry().push_back(TestCase{name, std::move(fn)});
    }
};

inline void Fail(const char* file, int line, const std::string& message) {
    std::ostringstream oss;
    oss << file << ":" << line << ": " << message;
    throw std::runtime_error(oss.str());
}

} // namespace swiftshot::test

#define SWIFTSHOT_TEST_CONCAT_INNER(a, b) a##b
#define SWIFTSHOT_TEST_CONCAT(a, b) SWIFTSHOT_TEST_CONCAT_INNER(a, b)

#define SWIFTSHOT_TEST(name) \
    static void name(); \
    static ::swiftshot::test::Registrar SWIFTSHOT_TEST_CONCAT(reg_, name)(#name, name); \
    static void name()

#define ASSERT_TRUE(expr) \
    do { \
        if (!(expr)) { \
            ::swiftshot::test::Fail(__FILE__, __LINE__, "ASSERT_TRUE failed: " #expr); \
        } \
    } while (false)

#define ASSERT_FALSE(expr) \
    do { \
        if (expr) { \
            ::swiftshot::test::Fail(__FILE__, __LINE__, "ASSERT_FALSE failed: " #expr); \
        } \
    } while (false)

#define ASSERT_EQ(actual, expected) \
    do { \
        const auto& _a = (actual); \
        const auto& _e = (expected); \
        if (!(_a == _e)) { \
            std::ostringstream _oss; \
            _oss << "ASSERT_EQ failed: " #actual " != " #expected; \
            ::swiftshot::test::Fail(__FILE__, __LINE__, _oss.str()); \
        } \
    } while (false)

#ifdef SWIFTSHOT_TEST_MAIN
int main() {
    const auto& cases = ::swiftshot::test::Registry();
    int failed = 0;
    for (const auto& tc : cases) {
        try {
            tc.fn();
            std::cout << "[PASS] " << tc.name << "\n";
        } catch (const std::exception& ex) {
            ++failed;
            std::cerr << "[FAIL] " << tc.name << " — " << ex.what() << "\n";
        } catch (...) {
            ++failed;
            std::cerr << "[FAIL] " << tc.name << " — unknown exception\n";
        }
    }
    std::cout << "Summary: " << (cases.size() - static_cast<size_t>(failed))
              << "/" << cases.size() << " passed.\n";
    return failed == 0 ? 0 : 1;
}
#endif
