// src/nx/NxDspBench.h on the PC: the user's dsstdfx.bin and default.xbe, the output hashes and the time per frame of
// both modes. From the repository root, in the devkitPro image (its host g++), after tools/build.sh made build/base:
//   g++ -O3 -std=c++20 -ffp-contract=off -Isrc -Ibuild/base/src tools/dsp_bench.cpp build/base/src/audio/dsp/*.cpp
//       build/base/src/core/XbeImage.cpp build/base/src/core/fs/{Vfs,ImgArchive,Xdvdfs}.cpp -o build/dsp_bench
//   build/dsp_bench gamefolder
#include "core/XbeImage.h"
#include "core/fs/Vfs.h"
#include "nx/NxDspBench.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace fut;

int main(int argc, char** argv) {
    if (argc < 2) return std::fprintf(stderr, "dsp_bench <game folder>\n"), 2;
    fs::Vfs vfs;
    std::string error;
    std::vector<u8> fx, xbe;
    if (!vfs.Open(argv[1], error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    if (!vfs.ReadFile("xbox/dsstdfx.bin", fx) || !vfs.ReadFile("default.xbe", xbe))
        return std::fprintf(stderr, "xbox/dsstdfx.bin or default.xbe missing\n"), 1;
    xbe::XbeImage image;                         // (the PAL build in the NTSC layout, as the game reads it)
    if (!image.Load(xbe, &error)) return std::fprintf(stderr, "default.xbe: %s\n", error.c_str()), 1;
    for (const bool game : {true, false}) {
        u64 hash = 0;
        double us = 0;
        if (!nx::DspBenchRun(fx, image.Bytes(), game, hash, us, error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
        std::printf("%-5s hash %016llx  %.2f us per frame\n", game ? "game" : "full", (unsigned long long)hash, us);
    }
    return 0;
}
