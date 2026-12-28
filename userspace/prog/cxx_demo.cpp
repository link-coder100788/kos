// C++ on KOS: the language features that need the runtime (exceptions,
// RTTI, static constructors and destructors, thread-safe statics) and a
// tour of the standard library, libc++. Prints "c++ ok" if everything
// worked, else what didn't.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <random>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>

static int failures;

static void check(bool ok, const std::string& what) {
    if (!ok) {
        std::cout << "FAIL: " << what << "\n";
        failures++;
    }
}

// A static object: constructed before main (the dynamic linker runs
// .init_array), destroyed at exit (__cxa_atexit).
struct Global {
    int value = 0;
    Global() { value = 42; }
    ~Global() { std::cout.flush(); }
};
static Global global;

struct Shape {
    virtual ~Shape() = default;
    virtual double area() const = 0;
};
struct Square : Shape {
    double side;
    explicit Square(double s) : side(s) {}
    double area() const override { return side * side; }
};
struct Circle : Shape {
    double r;
    explicit Circle(double r) : r(r) {}
    double area() const override { return 3.0 * r * r; }
};

struct MyError : std::runtime_error {
    int code;
    MyError(const std::string& what, int code) : std::runtime_error(what), code(code) {}
};

static void thrower(int depth) {
    if (depth == 0) throw MyError("deep", 7);
    std::vector<int> v(depth);  // destroyed as the exception unwinds past
    thrower(depth - 1);
}

static int counted() {
    static int calls = 0;
    // A thread-safe local static (__cxa_guard_acquire).
    static const int first = ++calls;
    return first;
}

int main() {
    check(global.value == 42, "a static constructor ran");

    // Exceptions: our own type through several frames, and libc++'s own.
    try {
        thrower(5);
        check(false, "no exception");
    } catch (const MyError& e) {
        check(e.code == 7 && std::string(e.what()) == "deep", "caught MyError");
    }
    try {
        (void)std::stoi("not a number");
        check(false, "stoi threw nothing");
    } catch (const std::invalid_argument&) {
    }
    try {
        std::vector<int>().at(3);
        check(false, "at() threw nothing");
    } catch (const std::out_of_range& e) {
        check(std::string(e.what()).size() > 0, "out_of_range has a message");
    }
    try {
        throw 3.5;
    } catch (double d) {
        check(d == 3.5, "caught a double");
    }

    // RTTI.
    std::vector<std::unique_ptr<Shape>> shapes;
    shapes.push_back(std::make_unique<Square>(2));
    shapes.push_back(std::make_unique<Circle>(1));
    double total = 0;
    int squares = 0;
    for (auto& s : shapes) {
        total += s->area();
        if (dynamic_cast<Square*>(s.get())) squares++;
    }
    check(total == 7 && squares == 1, "virtual calls and dynamic_cast");
    const Shape& second = *shapes[1];
    check(typeid(second) == typeid(Circle), "typeid");

    // Containers and algorithms.
    std::vector<int> v(100);
    std::iota(v.begin(), v.end(), 1);
    std::shuffle(v.begin(), v.end(), std::mt19937(1234));
    std::sort(v.begin(), v.end());
    check(v.front() == 1 && v.back() == 100 && std::accumulate(v.begin(), v.end(), 0) == 5050, "sort and accumulate");
    std::map<std::string, int> m{{"b", 2}, {"a", 1}};
    std::unordered_map<int, std::string> u;
    for (int i = 0; i < 1000; i++) u[i] = std::to_string(i);
    check(m.begin()->first == "a" && u[999] == "999" && u.size() == 1000, "map and unordered_map");

    // Strings, streams, formatting.
    std::ostringstream os;
    os << "pi is " << 3.14159 << ", " << 42 << std::hex << " " << 255;
    check(os.str() == "pi is 3.14159, 42 ff", "ostringstream: " + os.str());
    std::istringstream is("12 34.5 word");
    int a;
    double b;
    std::string w;
    is >> a >> b >> w;
    check(a == 12 && b == 34.5 && w == "word", "istringstream");
    check(std::format("{:>5}|{:.2f}|{}", 42, 2.0 / 3, "x") == "   42|0.67|x", "std::format");
    check(std::to_string(1.5) == "1.500000" && std::stod("2.25") == 2.25, "to_string and stod");

    // optional, variant, function.
    std::optional<int> o;
    std::variant<int, std::string> var = std::string("hi");
    std::function<int(int)> twice = [](int x) { return 2 * x; };
    check(!o && std::get<std::string>(var) == "hi" && twice(21) == 42, "optional, variant, function");

    // Regex.
    std::smatch match;
    std::string text = "user@kos.local";
    check(std::regex_match(text, match, std::regex("(\\w+)@([\\w.]+)")) && match[2] == "kos.local", "regex");

    // Threads: a mutex, a condition variable, atomics, thread-safe statics.
    std::mutex mu;
    std::condition_variable cv;
    int ready = 0;
    std::atomic<int> sum{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; t++) {
        threads.emplace_back([&, t] {
            sum += t + 1;
            counted();
            std::lock_guard<std::mutex> lock(mu);
            ready++;
            cv.notify_one();
        });
    }
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&] { return ready == 4; });
    }
    for (auto& t : threads) t.join();
    check(sum == 10 && counted() == 1, "threads");

    // Time.
    auto start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto waited = std::chrono::steady_clock::now() - start;
    check(waited >= std::chrono::milliseconds(15), "steady_clock and sleep_for");

    // Files and std::filesystem.
    namespace fs = std::filesystem;
    fs::path dir = fs::current_path() / "cxx-demo";
    fs::remove_all(dir);
    check(fs::create_directories(dir / "sub"), "create_directories");
    {
        std::ofstream out(dir / "sub" / "f.txt");
        out << "line one\nline two\n";
    }
    std::ifstream in(dir / "sub" / "f.txt");
    std::string line;
    int lines = 0;
    while (std::getline(in, line)) lines++;
    check(lines == 2 && fs::file_size(dir / "sub" / "f.txt") == 18, "fstream and file_size");
    int entries = 0;
    for (auto& e : fs::recursive_directory_iterator(dir)) entries += e.exists();
    check(entries == 2, "recursive_directory_iterator");
    check(fs::remove_all(dir) == 3 && !fs::exists(dir), "remove_all");

    // Wide characters: wstring, wide streams, conversions, the C functions.
    std::wstring ws = L"h\u00e9llo \u4e16\u754c";  // "héllo 世界"
    check(ws.size() == 8 && ws[1] == 0xe9, "wstring");
    std::wostringstream wos;
    wos << L"n=" << 42 << L" " << 1.5 << L" " << ws;
    check(wos.str() == L"n=42 1.5 h\u00e9llo \u4e16\u754c", "wostringstream");
    std::wistringstream wis(L"17 2.5 word");
    int wi;
    double wd;
    std::wstring wword;
    wis >> wi >> wd >> wword;
    check(wi == 17 && wd == 2.5 && wword == L"word", "wistringstream");
    check(std::to_wstring(123) == L"123" && std::stoi(std::wstring(L"-45")) == -45, "to_wstring and stoi");
    check(std::format(L"{}-{:>4}", L"a", 7) == L"a-   7", "std::format with wchar_t");
    check(std::towupper(L'\u00e9') == L'\u00c9' && std::iswalpha(L'\u4e16'), "towupper and iswalpha");
    wchar_t wbuf[64];
    std::swprintf(wbuf, 64, L"%d|%ls|%s", 5, L"\u00e9t\u00e9", "ascii");
    check(std::wcscmp(wbuf, L"5|\u00e9t\u00e9|ascii") == 0, "swprintf with %ls");
    char nbuf[64];
    std::snprintf(nbuf, sizeof nbuf, "%ls/%lc", L"\u00e9", (wint_t)L'\u4e16');
    check(std::string(nbuf) == "\xc3\xa9/\xe4\xb8\x96", "printf %ls and %lc make UTF-8");
    wchar_t* wend;
    check(std::wcstod(L"3.25rest", &wend) == 3.25 && std::wcscmp(wend, L"rest") == 0, "wcstod");
    wchar_t tok[] = L"a,b,,c";
    wchar_t* save;
    int tokens = 0;
    for (wchar_t* t = std::wcstok(tok, L",", &save); t; t = std::wcstok(nullptr, L",", &save)) tokens++;
    check(tokens == 3, "wcstok");
    std::wcout << L"wide: " << ws << std::endl;

    // Randomness from the kernel (/dev/urandom).
    std::random_device rd;
    unsigned r1 = rd(), r2 = rd();
    check(r1 != r2, "random_device");

    if (failures) {
        std::cout << "c++: " << failures << " failed" << std::endl;
        return 1;
    }
    std::cout << "c++ ok" << std::endl;
    return 0;
}
