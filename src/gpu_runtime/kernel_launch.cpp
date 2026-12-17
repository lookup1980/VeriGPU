// forked from https://github.com/hughperkins/coriander, 8 april 2022

#include "kernel_launch_ext.h"
#include "kernel_launch.h"
#include "kernel_abi.h"

#include <algorithm>
#include <sys/stat.h>
#include <iostream>
#include <memory>
#include <vector>
#include <map>
#include <stdexcept>
#include <set>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <fstream>
#include <cassert>
#include <tuple>
// #include <experimental/filesystem>

#include "stringhelper.h"
#include "gpu_runtime.h"

// #include "cocl/DebugDumper.h"

using namespace std;
using namespace VeriGPU;

#ifdef VERIGPU_PRINT
#undef VERIGPU_PRINT
#endif

#define VERIGPU_SPAM_KERNELLAUNCH

#ifdef VERIGPU_SPAM_KERNELLAUNCH
#define VERIGPU_PRINT(x) std::cout << "[LAUNCH] " << x << std::endl;
#define WHEN_SPAMMING(x) x
#else
#define VERIGPU_PRINT(x)
#define WHEN_SPAMMING(x)
#endif

extern "C"
{
    void kernel_launch_assure_initialized(void);
}

void kernel_launch_assure_initialized(void)
{
}

// static std::string makePreferred(std::string path) {
//     return std::experimental::filesystem::path(path).make_preferred();
// }

static std::string makePreferred(std::string path) {
    // return std::experimental::filesystem::path(path).make_preferred();
    #ifdef _WIN32
        return std::replace(path.begin(), path.end(), '/', '\\');
    #endif // _WIN32
    return path;
}

static LaunchConfiguration launchConfiguration;
// One synchronous context. Different modules can contain the same symbol.
using KernelKey = tuple<string, string, vector<Arg::ArgKind>>;
static map<KernelKey, void *> programs;

void VeriGPU::resetKernelCache()
{
    launchConfiguration = LaunchConfiguration{};
    programs.clear();
}

size_t cuInit(unsigned int flags)
{
    return 0;
}

int cudaConfigureCall(
    dim3 grid,
    dim3 block, long long sharedMem, char *queue_as_voidstar)
{
    // pthread_mutex_lock(&launchMutex);
    // std::lock_guard< std::recursive_mutex > guard(launchMutex);
    // launchMutex.lock();
    // CoclStream *coclStream = (CoclStream *)queue_as_voidstar;
    // ThreadVars *v = getThreadVars();
    // if (coclStream == 0)
    // {
    //     coclStream = v->currentContext->default_stream.get();
    // }
    // CLQueue *clqueue = coclStream->clqueue;
    if (sharedMem != 0)
    {
        VERIGPU_PRINT("cudaConfigureCall: Not implemented: non-zero shared memory");
        throw runtime_error("cudaConfigureCall: Not implemented: non-zero shared memory");
    }
    int grid_x = grid.x;
    int grid_y = grid.y;
    int grid_z = grid.z;
    int block_x = block.x;
    int block_y = block.y;
    int block_z = block.z;

    // VERIGPU_PRINT("cudaConfigureCall(grid=" << grid << ",block=" << block << ",sharedMem=" << sharedMem << ",queue=" << (uint64_t)queue_as_voidstar << ")")

    launchConfiguration.grid[0] = grid_x;
    launchConfiguration.grid[1] = grid_y;
    launchConfiguration.grid[2] = grid_z;
    launchConfiguration.block[0] = block_x;
    launchConfiguration.block[1] = block_y;
    launchConfiguration.block[2] = block_z;
    return 0;
}

namespace VeriGPU
{
    size_t assemble(uint32_t offset, std::string assembly, vector<unsigned int> &codeWords, bool quiet) {
        // now we have to assemble it...
        // perhaps we can just use clang to assemble it???
        // anyway for now, first try using assembler.py
        // first we should write the assembler somewhere
        char *pString = std::getenv("VERIGPUDIR");
        if (pString == 0)
        {
            std::cout << "ERROR: You need to define VERIGPUDIR" << std::endl;
            throw std::runtime_error("ERROR: You need to define VERIGPUDIR");
        }
        std::string verigpuDir = pString;
        // std::cout << "VERIGPUDIR=" << verigpuDir << std::endl;

        std::ofstream of;
        std::string asmPath = makePreferred(verigpuDir + "/build/prog.asm");
        // std::cout << "asmPath " << asmPath << std::endl;
        of.open(asmPath);
        if(!of) {
            std::cout << "Failed to open file " << asmPath << std::endl;
            throw std::runtime_error("Failed to open file " + asmPath);
        }
        of << assembly << std::endl;
        of.close();
        std::string cmd_line = ("python3 " + makePreferred(verigpuDir + "/verigpu/assembler.py") +
                                " --in-asm " + makePreferred(verigpuDir + "/build/prog.asm") +
                                " --out-hex " + makePreferred(verigpuDir + "/build/prog.hex") +
                                " --offset " + std::to_string(offset));
        if (quiet) {
            cmd_line += " --quiet";
        }
        int ret = system(cmd_line.c_str());
        if (ret != 0)
            throw runtime_error("Kernel assembly failed");

        // now get size of file
        std::ifstream fin;
        fin.open(makePreferred(verigpuDir + "/build/prog.hex"));
        int numLines = 0;
        // std::string _;
        unsigned int codeWord;
        // codeWords.clear();
        // std::vector<unsigned int> codeWords;
        // while(std::getline(fin, _)) {
        while (fin >> hex >> codeWord)
        {
            numLines++;
            codeWords.push_back(codeWord);
        }
        fin.close();
        // std::cout << numLines << " lines in hex file" << std::endl;
        size_t kernelCodeSpaceNeeded = numLines << 2;
        // std::cout << "kernelCodeSpaceNeeded=" << kernelCodeSpaceNeeded << " bytes" << std::endl;
        // std::cout << "len(codeWords)" << codeWords.size() << std::endl;
        return kernelCodeSpaceNeeded;
    }

    std::string Int32Arg::str()
    {
        ostringstream oss;
        oss << "Int32Arg v=" << v;
        return oss.str();
    }

}

void configureKernel(const char *kernelName, const char *deviceriscvsourcecode)
{
    // cudaConfigureCall has already installed this launch's grid and block.
    launchConfiguration.args.clear();
    launchConfiguration.kernelName = kernelName;
    launchConfiguration.deviceriscvsourcecode = deviceriscvsourcecode;
}

void setKernelArgHostsideBuffer(char *, int)
{
    throw runtime_error("By-value kernel buffers are not supported");
}

void setKernelArgPointerVoid(void *ptr)
{
    if (ptr && !isDevicePointer(ptr))
        throw runtime_error("Invalid GPU kernel pointer");
    launchConfiguration.args.emplace_back(new PointerVoidArg(ptr));
}

void setKernelArgInt32(int value)
{
    launchConfiguration.args.emplace_back(new Int32Arg(value));
}

void setKernelArgFloat(float value)
{
    launchConfiguration.args.emplace_back(new FloatArg(value));
}

static void *loadProgram(const KernelKey &key)
{
    ostringstream program;
    for (size_t i = 0; i < get<2>(key).size(); ++i)
        program << "lw a" << i << ", " << argBase + i * sizeof(uint32_t) << "(x0)\n";
    program << "li sp, " << stackTop << "\n"
            << "jal x1, " << get<0>(key) << "\n"
            << "halt\n" << get<1>(key);

    // The loads are part of the assembled image, so relocation starts at entry.
    vector<uint32_t> code;
    const size_t size = assemble(0, program.str(), code, true);
    if (!size || size > UINT32_MAX)
        throw runtime_error("Invalid kernel image size");
    void *entry = allocateProgram(size);
    code.clear();
    if (assemble(reinterpret_cast<uintptr_t>(entry), program.str(), code, true) != size)
        throw runtime_error("Kernel image size changed during relocation");
    gpuCopyToDevice(entry, code.data(), size);
    return entry;
}

void kernelGo()
{
    auto &config = launchConfiguration;
    if (config.args.size() > maxKernelArgs)
        throw runtime_error("Kernel requires more than 8 argument registers");

    vector<uint32_t> words;
    vector<Arg::ArgKind> signature;
    for (const auto &arg : config.args)
    {
        signature.push_back(arg->getKind());
        words.push_back(arg->asUInt32());
    }
    config.args.clear();

    KernelKey key(config.kernelName, config.deviceriscvsourcecode, std::move(signature));
    auto it = programs.find(key);
    if (it == programs.end())
    {
        void *entry = loadProgram(key);
        it = programs.emplace(std::move(key), entry).first;
    }

    // The previous synchronous launch has completed. Only the data changes.
    if (!words.empty())
        gpuCopyToDevice(reinterpret_cast<void *>(argBase), words.data(), words.size() * sizeof(uint32_t));
    gpuLaunchKernel(it->second, 0, nullptr);
}
