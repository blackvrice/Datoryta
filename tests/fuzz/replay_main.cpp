// libFuzzer 없이 fuzz_open 의 입력 파일을 다시 실행하는 드라이버 (모든 컴파일러). 충돌 재현 · 말뭉치 회귀용.
//   fuzz_open_replay <file>...      인자가 없으면 빈 입력 하나
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

int main(int argc, char** argv) {
    if (argc < 2) {
        return LLVMFuzzerTestOneInput(nullptr, 0);
    }
    for (int i = 1; i < argc; ++i) {
        std::ifstream f(argv[i], std::ios::binary);
        if (!f) {
            std::fprintf(stderr, "cannot read %s\n", argv[i]);
            return 1;
        }
        std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
        std::printf("%s: ok (%zu bytes)\n", argv[i], bytes.size());
    }
    return 0;
}
