// Mochi: exercises libc++, libc++abi and libunwind.
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

static int checks, failures;
#define CHECK(c) (checks++, (c) ? (void)0 : (void)(failures++, std::cout << "FAIL line " << __LINE__ << ": " #c "\n"))

struct Base { virtual ~Base() = default; virtual int id() const { return 1; } };
struct Derived : Base { int id() const override { return 2; } };
struct Guard { int &n; ~Guard() { n++; } };

static int unwound;
static void thrower(int depth) {
	Guard g{unwound};
	if (depth == 0) throw std::runtime_error("deep");
	thrower(depth - 1);
}
struct Global { std::string s = "constructed"; } global;

int main() {
	CHECK(global.s == "constructed");
	try { thrower(10); CHECK(false); }
	catch (const std::exception &e) { CHECK(std::string(e.what()) == "deep" && unwound == 11); }
	try { std::vector<int>(3).at(5); CHECK(false); } catch (const std::out_of_range &) { CHECK(true); }

	std::unique_ptr<Base> p = std::make_unique<Derived>();
	CHECK(p->id() == 2 && dynamic_cast<Derived *>(p.get()) != nullptr);
	std::map<std::string, int> m{{"b", 2}, {"a", 1}};
	std::ostringstream os;
	for (auto &[k, v] : m) os << k << '=' << v << ';';
	CHECK(os.str() == "a=1;b=2;");
	CHECK(std::regex_replace(std::string("2026-01-02"), std::regex("(\\d+)-(\\d+)-(\\d+)"), "$3.$2.$1") == "02.01.2026");

	int sum = 0;
	std::mutex mu;
	std::vector<std::thread> ts;
	for (int i = 0; i < 4; i++) ts.emplace_back([&, i] { std::lock_guard l(mu); sum += i; });
	for (auto &t : ts) t.join();
	CHECK(sum == 6);
	auto f = std::async(std::launch::async, []() -> int { throw 5; });
	try { f.get(); CHECK(false); } catch (int v) { CHECK(v == 5); }

	namespace fs = std::filesystem;
	fs::path d = "/tmp/cxxtest.d";
	fs::create_directories(d / "x/y");
	{ std::ofstream(d / "x/file") << "text " << 12; }
	std::string word; int n = 0;
	std::ifstream(d / "x/file") >> word >> n;
	CHECK(word == "text" && n == 12);
	CHECK(std::distance(fs::recursive_directory_iterator(d), fs::recursive_directory_iterator()) == 3);
	CHECK(fs::remove_all(d) == 4);
	std::cout << "cxxtest: " << checks << " checks, " << failures << " failures" << std::endl;
	return failures != 0;
}
