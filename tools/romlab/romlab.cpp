#include "../setatest/fixture.h"
/*
 * SNESticle ROM Lab - deterministic whole-core host runner.
 *
 * ROM Lab executes the same portable SNES core used by the PS2 build,
 * snapshots every subsystem at frame boundaries and can compare the result
 * against another run. ROM images are never bundled with the tool.
 */

#include <algorithm>
#include <chrono>
#include <errno.h>
#include <filesystem>
#include <memory>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include "types.h"
#include "mixbuffer.h"
#include "audframeschedule.h"
#include "dataio.h"
#include "pixelformat.h"
#include "rendersurface.h"
#include "snes.h"
#include "sntiming.h"
#include "snperipheral.h"
#include "snsufami.h"
extern "C" {
#include "sncpu_c.h"
#include "snspc_c.h"
}
#include "snppucolor.h"
#include "sndbglog.h"
#include "snppurender.h"
#include "snppuoptcache.h"
#include "snppubglinecache.h"
#include "snstate.h"

#include "input_movie.h"
#include "romlab_hooks.h"
#include "state_io.h"
#include "trace.h"

extern "C" void DLog(const char *format, ...)
{
#if SNDBG_LOG
	va_list args;
	va_start(args, format);
	std::vfprintf(stderr, format, args);
	std::fputc('\n', stderr);
	va_end(args);
#else
    (void)format;
#endif
}

extern Bool g_RomLabSCPUPollFastPath;
extern Bool g_RomLabSA1ROMPollOnly;
extern Bool g_RomLabWRAMPollFastPath;
extern Uint64 g_RomLabWRAMPollSkipped;
extern Uint64 g_RomLabBlockMoveBytes;
extern Uint64 g_RomLabAPUPollReads;
extern Uint64 g_RomLabSCPUPollSkipped;
extern Uint64 g_RomLabSCPUPollExecuted;
extern Uint64 g_RomLabDspPendingReads, g_RomLabDspWriteSplits;
extern Uint64 g_RomLabDspFinalBlocks, g_RomLabDspEchoSaturations;


extern Bool SnesPPUCheckOffset8Row();
extern Bool g_RomLabOptCache;
extern Bool g_RomLabEarlyBGCache;
extern Bool g_RomLabBGBorrowPixels;
extern Uint32 g_RomLabBGPixelCopies, g_RomLabBGBorrowHits;
extern Uint32 g_RomLabEarlyBGHits, g_RomLabBGMapReloads;
extern Bool g_RomLabScanlineMetaCache;
extern Uint32 g_RomLabBGInfoHits, g_RomLabBGInfoDecodes, g_RomLabOBJRangeUses;
extern Uint32 g_RomLabOptHits, g_RomLabOptStores, g_RomLabNormalMode2Hits, g_RomLabOptMapHits, g_RomLabOptMapBypass;

namespace {

static const char *kVersion = "1";
static const uint32_t kVideoWidth = 256;
static const uint32_t kVideoHeight = SNESPPU_VISIBLE_LINES_OVERSCAN;

struct Options
{
    std::string RomPath;
    std::string StatePath;
    std::string SramPath;
    std::string InputPath;
    std::string TracePath;
    std::string ReferencePath;
    std::string CheckpointPath;
    std::string DumpDirectory;
    uint64_t Frames = 600;
    uint64_t Warmup = 0;
    size_t StallWindow = 120;
    bool Video = true;
    bool VerifyDeterminism = false;
    bool ForceState = false;
    bool ContinueOnDivergence = false;
    bool Quiet = false;
    bool AudioAudit = false;
};

// Optional native-rate PCM audit; only numeric summaries are emitted.
// Default ROM Lab still uses the silent deterministic mixer for existing
// CPU/PPU comparisons. This sink follows the same sample schedule as PS2.
struct AudioAuditStats
{
    uint64_t Frames = 0, Hash = UINT64_C(1469598103934665603);
    uint64_t LargeSteps = 0, Clipped = 0, ZeroFrames = 0;
    uint32_t PeakStep = 0, LongestZeroRun = 0;
};
class AudioAuditSink : public CMixBuffer
{
    Uint32 phase = 0, hz;
    Int16 previous[2] = {};
    uint32_t zeroRun = 0;
    bool havePrevious = false, measure = false;
public:
    AudioAuditStats Stats;
    explicit AudioAuditSink(bool pal) : hz(pal ? 50 : 60) {}
    void SetMeasured(bool enabled) { measure = enabled; }
    void GetFormat(Uint32 *rate, Uint32 *bits, Uint32 *channels) override
        { *rate = 32000; *bits = 16; *channels = 2; }
    Int32 GetOutputSamples() override
        { return AudFrameScheduleNext(&phase, 32000, hz, 4); }
    void OutputSamplesStereo(Int16 *l, Int16 *r, Int32 count) override
    {
        if (!measure) return;
        for (Int32 i=0; i<count; ++i)
        {
            const Int16 sample[2]={l[i],r[i]};
            bool large=false;
            for (unsigned ch=0;ch<2;++ch)
            {
                Stats.Hash ^= (Uint16)sample[ch];
                Stats.Hash *= UINT64_C(1099511628211);
                if (sample[ch]==32767 || sample[ch]==-32768) ++Stats.Clipped;
                if (havePrevious)
                {
                    const uint32_t step=(uint32_t)std::abs((int)sample[ch]-previous[ch]);
                    Stats.PeakStep=std::max(Stats.PeakStep,step);
                    large |= step>=16384;
                }
                previous[ch]=sample[ch];
            }
            havePrevious=true;
            Stats.LargeSteps += large;
            ++Stats.Frames;
            if (!sample[0] && !sample[1]) {
                ++Stats.ZeroFrames; ++zeroRun;
                Stats.LongestZeroRun=std::max(Stats.LongestZeroRun,zeroRun);
            } else zeroRun=0;
        }
    }
};

struct RunResult
{
    std::vector<RomLabFrameRecord> Records;
    std::unique_ptr<SnesStateT> FinalState;
    std::vector<uint8_t> LastVideo;
    uint64_t CoreNanoseconds = 0;
    AudioAuditStats Audio;
    uint64_t DspPendingReads=0, DspWriteSplits=0, DspFinalBlocks=0, DspEchoSaturations=0;

    uint32_t BGPixelCopies = 0, BGBorrowHits = 0, BGMapReloads = 0;
    uint32_t BGInfoHits = 0, BGInfoDecodes = 0, OBJRangeUses = 0;
    bool Diverged = false;
    uint64_t DivergenceIndex = 0;
    std::string Difference;
};

static void Usage(const char *program)
{
    fprintf(stderr,
        "SNESticle ROM Lab v%s\n"
        "\n"
        "Usage:\n"
        "  %s run --rom GAME.sfc [options]\n"
        "  %s diff TRACE_A.jsonl TRACE_B.jsonl\n"
        "  %s self-test\n"
        "\n"
        "Run options:\n"
        "  --state FILE          SNESticle raw or SNRSTATE save state\n"
        "  --sram FILE           raw cartridge SRAM (ignored when state is used)\n"
        "  --input FILE          sparse deterministic controller movie\n"
        "  --frames N            measured frames (default: 600)\n"
        "  --warmup N            unmeasured frames before capture\n"
        "  --trace FILE          write per-frame JSONL trace\n"
        "  --reference FILE      compare against a ROM Lab JSONL trace\n"
        "  --verify-determinism  replay twice and require exact hashes\n"
        "  --checkpoint FILE     write final PS2-compatible SNRSTATE file\n"
        "  --dump-dir DIR        dump final or first-divergence artifacts\n"
        "  --stall-window N      deadlock analysis window (default: 120)\n"
        "  --no-video            execute PPU state without framebuffer output\n"
        "  --force-state         allow ROM identity mismatch for a state\n"
        "  --continue            continue after a trace divergence\n"
        "  --audio-audit         render actual 32 kHz stereo PCM; report counts/hash only\n"
        "  --quiet               suppress normal progress and summary output\n",
        kVersion, program, program, program);
}

static bool ParseUnsigned(const char *text, uint64_t *value)
{
    if (!text || !*text || *text == '-')
        return false;
    char *end = NULL;
    unsigned long long parsed = strtoull(text, &end, 10);
    if (!end || *end || end == text)
        return false;
    *value = (uint64_t)parsed;
    return true;
}

static bool NeedValue(int argc, char **argv, int *index,
                      const char *option, std::string *value)
{
    if (*index + 1 >= argc)
    {
        fprintf(stderr, "%s requires a value\n", option);
        return false;
    }
    *value = argv[++*index];
    return true;
}

static bool ParseRunOptions(int argc, char **argv, int start,
                            Options *options)
{
    for (int i = start; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--rom")
        {
            if (!NeedValue(argc, argv, &i, "--rom", &options->RomPath))
                return false;
        }
        else if (arg == "--state")
        {
            if (!NeedValue(argc, argv, &i, "--state", &options->StatePath))
                return false;
        }
        else if (arg == "--sram")
        {
            if (!NeedValue(argc, argv, &i, "--sram", &options->SramPath))
                return false;
        }
        else if (arg == "--input")
        {
            if (!NeedValue(argc, argv, &i, "--input", &options->InputPath))
                return false;
        }
        else if (arg == "--trace")
        {
            if (!NeedValue(argc, argv, &i, "--trace", &options->TracePath))
                return false;
        }
        else if (arg == "--reference")
        {
            if (!NeedValue(argc, argv, &i, "--reference",
                           &options->ReferencePath))
                return false;
        }
        else if (arg == "--checkpoint")
        {
            if (!NeedValue(argc, argv, &i, "--checkpoint",
                           &options->CheckpointPath))
                return false;
        }
        else if (arg == "--dump-dir")
        {
            if (!NeedValue(argc, argv, &i, "--dump-dir",
                           &options->DumpDirectory))
                return false;
        }
        else if (arg == "--frames" || arg == "--warmup" ||
                 arg == "--stall-window")
        {
            if (i + 1 >= argc)
            {
                fprintf(stderr, "%s requires a value\n", arg.c_str());
                return false;
            }
            uint64_t value = 0;
            if (!ParseUnsigned(argv[++i], &value))
            {
                fprintf(stderr, "invalid value for %s\n", arg.c_str());
                return false;
            }
            if (arg == "--frames") options->Frames = value;
            else if (arg == "--warmup") options->Warmup = value;
            else options->StallWindow = (size_t)value;
        }
        else if (arg == "--no-video") options->Video = false;
        else if (arg == "--verify-determinism")
            options->VerifyDeterminism = true;
        else if (arg == "--force-state") options->ForceState = true;
        else if (arg == "--continue") options->ContinueOnDivergence = true;
        else if (arg == "--audio-audit") options->AudioAudit = true;
        else if (arg == "--quiet") options->Quiet = true;
        else
        {
            fprintf(stderr, "unknown option: %s\n", arg.c_str());
            return false;
        }
    }
    if (options->RomPath.empty())
    {
        fprintf(stderr, "--rom is required\n");
        return false;
    }
    if (!options->Frames)
    {
        fprintf(stderr, "--frames must be greater than zero\n");
        return false;
    }
    return true;
}

static bool OpenRom(const std::string &path, SnesRom *rom,
                    std::string *error)
{
    CFileIO file;
    if (!file.Open(path.c_str(), "rb"))
    {
        *error = "cannot open ROM: " + path;
        return false;
    }
    Emu::Rom::LoadErrorE result = rom->LoadRom(&file);
    if (result != Emu::Rom::LOADERROR_NONE)
    {
        char message[128];
        snprintf(message, sizeof(message), "cannot load ROM (error %d): ",
                 (int)result);
        *error = message + path;
        return false;
    }
    return true;
}

static bool WritePPM(const std::filesystem::path &path,
                     const std::vector<uint8_t> &rgba, std::string *error)
{
    FILE *file = fopen(path.string().c_str(), "wb");
    if (!file)
    {
        *error = "cannot create image '" + path.string() + "': " +
                 strerror(errno);
        return false;
    }
    fprintf(file, "P6\n%u %u\n255\n", kVideoWidth, kVideoHeight);
    bool ok = true;
    for (size_t i = 0; i < rgba.size(); i += 4)
    {
        if (fwrite(&rgba[i], 1, 3, file) != 3)
        {
            ok = false;
            break;
        }
    }
    if (fclose(file)) ok = false;
    if (!ok) *error = "cannot write image: " + path.string();
    return ok;
}

static bool DumpArtifacts(const Options &options, const char *label,
                          uint64_t index, const SnesStateT &state,
                          const std::vector<uint8_t> &video,
                          bool restorable, std::string *error)
{
    if (options.DumpDirectory.empty())
        return true;
    std::error_code fsError;
    std::filesystem::create_directories(options.DumpDirectory, fsError);
    if (fsError)
    {
        *error = "cannot create dump directory: " + fsError.message();
        return false;
    }

    char base[64];
    snprintf(base, sizeof(base), "%s-%06llu", label,
             (unsigned long long)index);
    std::filesystem::path directory(options.DumpDirectory);
    if (!RomLabStateIO::SaveRawState(
            (directory / (std::string(base) + (restorable ? ".state" : ".snapshot"))).string(),
            state, error))
        return false;
    if (!video.empty() && !WritePPM(
            directory / (std::string(base) + ".ppm"), video, error))
        return false;

    std::filesystem::path opcodes = directory /
        (std::string(base) + "-opcodes.txt");
    FILE *file = fopen(opcodes.string().c_str(), "wb");
    if (!file)
    {
        *error = "cannot create opcode dump: " + opcodes.string();
        return false;
    }
    RomLabHooks::DumpRecent(file);
    bool ok = !fclose(file);
    if (!ok) *error = "cannot write opcode dump: " + opcodes.string();
    return ok;
}

static bool PrepareInitialState(SnesRom &rom, const Options &options,
                                SnesStateT *initial, std::string *error)
{
    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();

    RomLabStateIO::RomIdentity identity = RomLabStateIO::Identify(rom);
    if (!options.StatePath.empty())
    {
        SnesStateT loaded;
        if (!RomLabStateIO::LoadState(options.StatePath, identity,
                                      options.ForceState, &loaded, error))
            return false;
        if (!system.RestoreState(&loaded))
        {
            *error = "core rejected the decoded SNESticle state";
            return false;
        }
    }
    else if (!options.SramPath.empty())
    {
        size_t bytes = (size_t)system.GetSRAMBytes();
        if (!bytes)
        {
            *error = "this cartridge does not expose battery SRAM";
            return false;
        }
        if (!RomLabStateIO::LoadSRAM(options.SramPath,
                                     system.GetSRAMData(), bytes, error))
            return false;
    }

    system.SaveState(initial);
    return true;
}

static RunResult RunOnce(SnesRom &rom, const Options &options,
                         const SnesStateT &initial, InputMovie movie,
                         const std::vector<RomLabFrameRecord> *reference,
                         FILE *trace, std::string *error)
{
    RunResult result;
    result.FinalState.reset(new SnesStateT);
    result.Records.reserve((size_t)options.Frames);

    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();
    if (!system.RestoreState(const_cast<SnesStateT *>(&initial)))
    {
        *error = "cannot restore initial state";
        return result;
    }

    std::vector<uint8_t> video;
    CRenderSurface surface;
    CRenderSurface *target = NULL;
    if (options.Video)
    {
        video.resize((size_t)kVideoWidth * kVideoHeight * 4);
        surface.Set(video.data(), kVideoWidth, kVideoHeight,
                    kVideoWidth * 4,
                    PixelFormatGetByEnum(PIXELFORMAT_RGBA8));
        target = &surface;
    }

    RomLabHooks::Reset();
    RomLabHooks::SetMainCpu(system.GetCpu());
    movie.Reset();
    g_RomLabBGPixelCopies = g_RomLabBGBorrowHits = g_RomLabBGMapReloads = 0;
    g_RomLabBGInfoHits = g_RomLabBGInfoDecodes = g_RomLabOBJRangeUses = 0;

    AudioAuditSink audio(rom.m_eVideoType == SNROM_VIDEO_PAL);
    g_RomLabDspPendingReads=g_RomLabDspWriteSplits=0;
    g_RomLabDspFinalBlocks=g_RomLabDspEchoSaturations=0;

    const uint64_t totalFrames = options.Warmup + options.Frames;
    for (uint64_t relativeFrame = 0; relativeFrame < totalFrames;
         ++relativeFrame)
    {
        if (!video.empty())
            memset(video.data(), 0, video.size());
        const Emu::SysInputT &input = movie.Get(relativeFrame);
        RomLabHooks::BeginFrame();
        std::chrono::steady_clock::time_point begin =
            std::chrono::steady_clock::now();
        if (relativeFrame==options.Warmup)
        {
            g_RomLabDspPendingReads=g_RomLabDspWriteSplits=0;
            g_RomLabDspFinalBlocks=g_RomLabDspEchoSaturations=0;
        }
        audio.SetMeasured(relativeFrame >= options.Warmup);
        system.ExecuteFrame(const_cast<Emu::SysInputT *>(&input), target,
            options.AudioAudit ? &audio : NULL,
            options.AudioAudit ? Emu::System::MODE_ACCURATENONDETERMINISTIC
                               : Emu::System::MODE_ACCURATEDETERMINISTIC);
        std::chrono::steady_clock::time_point end =
            std::chrono::steady_clock::now();

        if (relativeFrame < options.Warmup)
            continue;

        uint64_t index = relativeFrame - options.Warmup;
        uint64_t nanoseconds = (uint64_t)
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin)
                .count();
        result.CoreNanoseconds += nanoseconds;
        system.SaveState(result.FinalState.get());
        uint32_t videoHash = video.empty() ? 0 :
            RomLabStateIO::Hash32(video.data(), video.size());
        RomLabFrameRecord record = RomLabBuildFrameRecord(
            index, nanoseconds, *result.FinalState, videoHash,
            (size_t)std::max(0, system.GetSRAMBytes()),
            RomLabHooks::GetFrameStats());
        result.Records.push_back(record);
        result.LastVideo = video;

        if (trace && !RomLabWriteTraceFrame(trace, record, error))
            return result;

        if (reference)
        {
            bool frameDiverged = false;
            std::string frameDifference;
            if (index >= reference->size())
            {
                frameDiverged = true;
                frameDifference = "reference-ended";
            }
            else
            {
                frameDifference = RomLabCompareFrames(
                    (*reference)[(size_t)index], record);
                frameDiverged = !frameDifference.empty();
            }
            if (frameDiverged)
            {
                bool firstDivergence = !result.Diverged;
                if (!result.Diverged)
                {
                    result.Diverged = true;
                    result.DivergenceIndex = index;
                    result.Difference = frameDifference;
                }
                if (firstDivergence &&
                    !DumpArtifacts(options, "divergence", index,
                                   *result.FinalState, video, true, error))
                    return result;
                if (!options.ContinueOnDivergence)
                    break;
            }
        }
    }
    result.Audio=audio.Stats;
    result.DspPendingReads=g_RomLabDspPendingReads;
    result.DspWriteSplits=g_RomLabDspWriteSplits;
    result.DspFinalBlocks=g_RomLabDspFinalBlocks;
    result.DspEchoSaturations=g_RomLabDspEchoSaturations;

    result.BGPixelCopies = g_RomLabBGPixelCopies;
    result.BGBorrowHits = g_RomLabBGBorrowHits;
    result.BGMapReloads = g_RomLabBGMapReloads;
    result.BGInfoHits = g_RomLabBGInfoHits;
    result.BGInfoDecodes = g_RomLabBGInfoDecodes;
    result.OBJRangeUses = g_RomLabOBJRangeUses;
    return result;
}

static double Percentile(std::vector<uint64_t> values, double percentile)
{
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    size_t index = (size_t)((values.size() - 1) * percentile);
    return (double)values[index] / 1000000.0;
}

static void PrintRunSummary(const Options &options, const RunResult &result,
                            const RomLabStallResult &stall)
{
    if (result.Records.empty())
        return;
    std::vector<uint64_t> durations;
    durations.reserve(result.Records.size());
    for (size_t i = 0; i < result.Records.size(); ++i)
        durations.push_back(result.Records[i].CoreNanoseconds);
    double fps = result.CoreNanoseconds
        ? (double)result.Records.size() * 1000000000.0 /
          (double)result.CoreNanoseconds : 0.0;
    const RomLabFrameRecord &last = result.Records.back();

    printf("Result: frames=%zu host-core=%.2f fps frame-ms p50/p95/max="
           "%.3f/%.3f/%.3f\n",
           result.Records.size(), fps,
           Percentile(durations, 0.50), Percentile(durations, 0.95),
           Percentile(durations, 1.00));
    printf("BG pixels: copies=%u borrowed=%u map-reloads=%u\n",
           result.BGPixelCopies, result.BGBorrowHits, result.BGMapReloads);
    printf("Scanline metadata: BG hits=%u decodes=%u OBJ ranges borrowed=%u\n",
           result.BGInfoHits, result.BGInfoDecodes, result.OBJRangeUses);
    printf("Last: frame=%u CPU=%06X SPC=%04X APU cpu->spc="
           "%02X/%02X/%02X/%02X spc->cpu=%02X/%02X/%02X/%02X\n",
           last.EmulatedFrame, last.CpuPC, last.SpcPC,
           last.CpuToSpc[0], last.CpuToSpc[1], last.CpuToSpc[2],
           last.CpuToSpc[3], last.SpcToCpu[0], last.SpcToCpu[1],
           last.SpcToCpu[2], last.SpcToCpu[3]);
    if (stall.Possible)
    {
        printf("Warning: possible deadlock from capture index %llu to %llu "
               "(%zu CPU frame-boundary PCs, stable video/PPU and APU ports).\n",
               (unsigned long long)stall.FirstIndex,
               (unsigned long long)stall.LastIndex,
               stall.DistinctCpuPCs);
    }
    uint64_t missing = RomLabHooks::GetUnimplementedSpcCount();
    if (missing)
    {
        printf("ERROR: SPC700 executed %llu unimplemented instruction(s): %s\n",
               (unsigned long long)missing,
               RomLabHooks::GetUnimplementedSpcSummary().c_str());
    }
    uint64_t missingCpu = RomLabHooks::GetUnimplementedCpuCount();
    if (missingCpu)
    {
        printf("ERROR: 65C816/SA-1 executed %llu unimplemented "
               "instruction(s): %s\n",
               (unsigned long long)missingCpu,
               RomLabHooks::GetUnimplementedCpuSummary().c_str());
    }
    uint64_t unhandled = RomLabHooks::GetUnhandledAccessCount();
    if (unhandled)
    {
        printf("Candidates: %llu unhandled/open-bus access(es); hottest: %s\n",
               (unsigned long long)unhandled,
               RomLabHooks::GetUnhandledAccessSummary().c_str());
    }
    if (options.AudioAudit)
        printf("Audio audit: stereo-frames=%llu hash=%016llX peak-step=%u "
               "steps>=16384=%llu clipped-channel-samples=%llu "
               "zero-frames=%llu longest-zero-run=%u (native PCM, not a click detector)\n",
               (unsigned long long)result.Audio.Frames,
               (unsigned long long)result.Audio.Hash, result.Audio.PeakStep,
               (unsigned long long)result.Audio.LargeSteps,
               (unsigned long long)result.Audio.Clipped,
               (unsigned long long)result.Audio.ZeroFrames,
               result.Audio.LongestZeroRun);
    if (options.AudioAudit)
        printf("DSP audit: pending-reads=%llu write-splits=%llu final-BRR-blocks=%llu "
               "echo-overflow-prevented=%llu\n",
               (unsigned long long)result.DspPendingReads,
               (unsigned long long)result.DspWriteSplits,
               (unsigned long long)result.DspFinalBlocks,
               (unsigned long long)result.DspEchoSaturations);
    if (!options.TracePath.empty())
        printf("Trace: %s\n", options.TracePath.c_str());
}

static int RunCommand(const Options &options)
{
    // Opt in to the SA-1 ROM/private-WRAM span alone for replay differential.
    const char *sa1RomPoll=getenv("ROMLAB_SA1_ROM_POLL");
    g_RomLabSA1ROMPollOnly=sa1RomPoll && strcmp(sa1RomPoll,"1")==0;
    const char *sa1Poll=getenv("ROMLAB_SA1_POLL");
    g_RomLabSCPUPollFastPath=sa1Poll && strcmp(sa1Poll,"1")==0;

    std::string error;
    SnesRom rom;
    if (!OpenRom(options.RomPath, &rom, &error))
    {
        fprintf(stderr, "ROM Lab: %s\n", error.c_str());
        return 1;
    }
    RomLabStateIO::RomIdentity identity = RomLabStateIO::Identify(rom);
    InputMovie movie;
    if (!options.InputPath.empty() && !movie.Load(options.InputPath, &error))
    {
        fprintf(stderr, "ROM Lab: %s\n", error.c_str());
        return 1;
    }

    std::unique_ptr<SnesStateT> initial(new SnesStateT);
    if (!PrepareInitialState(rom, options, initial.get(), &error))
    {
        fprintf(stderr, "ROM Lab: %s\n", error.c_str());
        return 1;
    }

    std::vector<RomLabFrameRecord> reference;
    if (!options.ReferencePath.empty())
    {
        uint32_t referenceCRC = 0;
        if (!RomLabLoadTrace(options.ReferencePath, &reference,
                             &referenceCRC, &error))
        {
            fprintf(stderr, "ROM Lab: %s\n", error.c_str());
            return 1;
        }
        if (referenceCRC && referenceCRC != identity.CRC32)
        {
            fprintf(stderr,
                "ROM Lab: reference trace is for ROM %08X, current ROM is %08X\n",
                referenceCRC, identity.CRC32);
            return 1;
        }
    }

    FILE *trace = NULL;
    if (!options.TracePath.empty())
    {
        trace = fopen(options.TracePath.c_str(), "wb");
        if (!trace)
        {
            fprintf(stderr, "ROM Lab: cannot create trace '%s': %s\n",
                    options.TracePath.c_str(), strerror(errno));
            return 1;
        }
        if (!RomLabWriteTraceHeader(trace,
                rom.GetRomTitle() ? rom.GetRomTitle() : "",
                rom.GetMapperName() ? rom.GetMapperName() : "",
                rom.m_eVideoType == SNROM_VIDEO_PAL ? "PAL" : "NTSC",
                identity.CRC32, identity.Bytes, identity.Flags,
                (uint32_t)sizeof(SnesStateT), options.Video, &error))
        {
            fclose(trace);
            fprintf(stderr, "ROM Lab: %s\n", error.c_str());
            return 1;
        }
    }

    if (!options.Quiet)
    {
        printf("SNESticle ROM Lab v%s\n", kVersion);
        printf("ROM: %s | %s | %s | CRC32 %08X | %u bytes\n",
               rom.GetRomTitle() ? rom.GetRomTitle() : "",
               rom.GetMapperName() ? rom.GetMapperName() : "",
               rom.m_eVideoType == SNROM_VIDEO_PAL ? "PAL" : "NTSC",
               identity.CRC32, identity.Bytes);
        printf("Start: frame=%u | capture=%llu | warmup=%llu | video=%s | "
               "state-bytes=%zu\n",
               initial->uFrame, (unsigned long long)options.Frames,
               (unsigned long long)options.Warmup,
               options.Video ? "on" : "off", sizeof(SnesStateT));
    }

    RunResult result = RunOnce(rom, options, *initial, movie,
        reference.empty() ? NULL : &reference, trace, &error);
    if (!error.empty())
    {
        if (trace) fclose(trace);
        fprintf(stderr, "ROM Lab: %s\n", error.c_str());
        return 1;
    }

    RomLabStallResult stall = RomLabDetectStall(result.Records,
                                                options.StallWindow);
    if (!result.Diverged && !options.DumpDirectory.empty() &&
        result.FinalState && !result.Records.empty() &&
        !DumpArtifacts(options, "final", result.Records.back().Index,
                       *result.FinalState, result.LastVideo, true, &error))
    {
        if (trace) fclose(trace);
        fprintf(stderr, "ROM Lab: %s\n", error.c_str());
        return 1;
    }
    if (trace)
    {
        RomLabWriteTraceSummary(trace, result.Records.size(),
            result.CoreNanoseconds, result.Diverged,
            result.DivergenceIndex, stall.Possible, &error);
        if (fclose(trace) && error.empty()) error = "cannot close trace";
        if (!error.empty())
        {
            fprintf(stderr, "ROM Lab: %s\n", error.c_str());
            return 1;
        }
    }

    if (result.Diverged)
    {
        fprintf(stderr,
            "DIVERGENCE at capture index %llu: %s\n",
            (unsigned long long)result.DivergenceIndex,
            result.Difference.c_str());
    }

    if (options.VerifyDeterminism && !result.Diverged)
    {
        Options verifyOptions = options;
        verifyOptions.TracePath.clear();
        verifyOptions.ReferencePath.clear();
        RunResult verification = RunOnce(rom, verifyOptions, *initial, movie,
                                          &result.Records, NULL, &error);
        if (!error.empty())
        {
            fprintf(stderr, "ROM Lab: %s\n", error.c_str());
            return 1;
        }
        if (verification.Diverged ||
            verification.Records.size() != result.Records.size())
        {
            fprintf(stderr,
                "NONDETERMINISTIC at capture index %llu: %s\n",
                (unsigned long long)verification.DivergenceIndex,
                verification.Difference.c_str());
            return 3;
        }
        if (options.AudioAudit &&
            (verification.Audio.Frames != result.Audio.Frames ||
             verification.Audio.Hash != result.Audio.Hash))
        {
            fprintf(stderr, "NONDETERMINISTIC audio PCM hash or sample count\n");
            return 3;
        }
        if (!options.Quiet)
            printf("Determinism: exact match across %zu frames.\n",
                   result.Records.size());
    }

    if (!options.CheckpointPath.empty())
    {
        if (!result.FinalState || !RomLabStateIO::SaveStateFile(
                options.CheckpointPath, identity, *result.FinalState,
                0, 1, &error))
        {
            fprintf(stderr, "ROM Lab: %s\n", error.c_str());
            return 1;
        }
        if (!options.Quiet)
            printf("Checkpoint: %s\n", options.CheckpointPath.c_str());
    }

    if (!options.Quiet)
        PrintRunSummary(options, result, stall);

    if (result.Diverged)
        return 2;
    if (RomLabHooks::GetUnimplementedSpcCount() ||
        RomLabHooks::GetUnimplementedCpuCount())
        return 4;
    return 0;
}

static int DiffCommand(const std::string &leftPath,
                       const std::string &rightPath)
{
    std::vector<RomLabFrameRecord> left;
    std::vector<RomLabFrameRecord> right;
    uint32_t leftCRC = 0, rightCRC = 0;
    std::string error;
    if (!RomLabLoadTrace(leftPath, &left, &leftCRC, &error) ||
        !RomLabLoadTrace(rightPath, &right, &rightCRC, &error))
    {
        fprintf(stderr, "ROM Lab: %s\n", error.c_str());
        return 1;
    }
    if (leftCRC && rightCRC && leftCRC != rightCRC)
    {
        fprintf(stderr, "ROM Lab: traces use different ROMs (%08X != %08X)\n",
                leftCRC, rightCRC);
        return 1;
    }
    size_t common = std::min(left.size(), right.size());
    for (size_t i = 0; i < common; ++i)
    {
        std::string difference = RomLabCompareFrames(left[i], right[i]);
        if (!difference.empty())
        {
            printf("DIVERGENCE index=%zu frame=%u: %s\n", i,
                   right[i].EmulatedFrame, difference.c_str());
            return 2;
        }
    }
    if (left.size() != right.size())
    {
        printf("DIVERGENCE index=%zu: trace lengths differ (%zu != %zu)\n",
               common, left.size(), right.size());
        return 2;
    }
    printf("MATCH: %zu frame checkpoints are identical.\n", common);
    return 0;
}

static std::vector<uint8_t> BuildSelfTestRom()
{
    std::vector<uint8_t> rom(0x8000, 0xFF);
    rom[0x0000] = 0x78; // SEI
    rom[0x0001] = 0x80; // BRA -2
    rom[0x0002] = 0xFE;

    SNRomInfoT *header = (SNRomInfoT *)&rom[0x7FC0];
    memset(header, 0, sizeof(*header));
    memset(header->Title, ' ', sizeof(header->Title));
    memcpy(header->Title, "ROMLAB SELF TEST", 16);
    header->RomMakeup = 0x20;
    header->RomType = 0;
    header->RomSize = 5;
    header->SRAMSize = 0;
    header->Country = 1;
    header->License = 0x33;
    header->Checksum = 0x1234;
    header->InverseChecksum = (uint16_t)~header->Checksum;
    for (size_t vector = 0x7FFA; vector <= 0x7FFE; vector += 2)
    {
        rom[vector] = 0x00;
        rom[vector + 1] = 0x80;
    }
    return rom;
}

static bool CheckCX4Bus()
{
    auto image=BuildSelfTestRom();
    image.resize(0x100000,0);
    auto *header=(SNRomInfoT *)&image[0x7fc0];
    memset(header->Title,' ',sizeof(header->Title));
    memcpy(header->Title,"CX4 SYNTHETIC",13);
    header->RomType=0xf3; header->RomSize=0x0a; header->SRAMSize=0;
    image[0x900]=0x19; image[0x901]=0x87; image[0x902]=0xd2;

    CMemFileIO file; file.Open(image.data(),(Uint32)image.size());
    SnesRom rom;
    if(rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE ||
       !(rom.m_Flags&SNROM_FLAG_CX4) || rom.GetSRAMBytes()!=0) { fprintf(stderr,"CX4 integration failed at %d\n",__LINE__); return false; }
    auto sys=std::make_unique<SnesSystem>();
    sys->SetSnesRom(&rom); sys->Reset();
    SNCpuT *cpu=sys->GetCpu();
    auto w=[&](unsigned a,unsigned v) { SNCPUWrite8(cpu,a,Uint8(v)); };
    auto r=[&](unsigned a) { return SNCPURead8(cpu,a); };
    // The CPU and internal DMA access the same LoROM-backed chip on all mirrors.
    w(0x007f40,0);w(0x807f41,0x89);w(0x3f7f42,0);
    w(0xbf7f43,3);w(0x007f44,0);w(0x807f45,0);w(0x3f7f46,0x60);
    w(0xbf7f47,0);
    if(r(0x006000)!=0x19 || r(0x806001)!=0x87 || r(0x3f6002)!=0xd2 ||
       r(0xbf7f5e)!=0) { fprintf(stderr,"CX4 integration failed at %d\n",__LINE__); return false; }
    w(0x007f80,5);w(0x807f81,0);w(0x3f7f82,0);
    w(0xbf7f83,7);w(0x007f84,0);w(0x807f85,0);
    auto state=std::make_unique<SnesStateT>();
    sys->SaveState(state.get());
    auto multiply=[&]() { w(0xbf7f4f,0x25); return r(0x007f80)==35; };
    if(!multiply()) { fprintf(stderr,"CX4 integration failed at %d\n",__LINE__); return false; }
    w(0x006000,0x55);
    const bool restored=sys->RestoreState(state.get());
    const unsigned data=r(0x806000);
    const bool multiplied=multiply();
    if(!restored || data!=0x19 || !multiplied) {
        fprintf(stderr,"CX4 restore=%d data=%x multiply=%d marker=%02x%02x%02x%02x\n",restored,data,multiplied,
            state->SRam[SNStateCX4Offset],state->SRam[SNStateCX4Offset+1],
            state->SRam[SNStateCX4Offset+2],state->SRam[SNStateCX4Offset+3]);return false;
    }
    auto after=std::make_unique<SnesStateT>();sys->SaveState(after.get());
    // A legacy state has no CX4 chip payload. Reject rather than resume with
    // the live chip at a different point; failed restoration must be inert.
    state->SRam[SNStateCX4Offset]=0;
    if(sys->RestoreState(state.get()) || r(0x007f80)!=35) { fprintf(stderr,"CX4 integration failed at %d\n",__LINE__); return false; }
    sys->SaveState(state.get());
    if(memcmp(after.get(),state.get(),sizeof(SnesStateT))) { fprintf(stderr,"CX4 integration failed at %d\n",__LINE__); return false; }

    // A retail-looking title on an ordinary board must not select CX4.
    header->RomType=0;memset(header->Title,' ',sizeof(header->Title));
    memcpy(header->Title,"MEGAMAN X2",10);
    CMemFileIO file2;file2.Open(image.data(),(Uint32)image.size());
    SnesRom plain;
    if(plain.LoadRom(&file2)!=Emu::Rom::LOADERROR_NONE ||
       (plain.m_Flags&SNROM_FLAG_CX4)) { fprintf(stderr,"CX4 integration failed at %d\n",__LINE__); return false; }
    sys->SetSnesRom(&plain);sys->Reset();
    // Old state layout on non-CX4 carts is unchanged.
    sys->SaveState(state.get());
    return sys->RestoreState(state.get());
}

static bool CheckST010Bus()
{
    auto image=BuildSelfTestRom();
    image.resize(0x100000,0);
    auto *header=(SNRomInfoT *)&image[0x7fc0];
    memset(header->Title,' ',sizeof(header->Title));
    memcpy(header->Title,"ST010 TEST",10);
    header->RomType=0xf6; header->RomSize=0x0a; header->SRAMSize=0;
    image[0x7fbf]=1; image[0x80000]=0x9d;
    CMemFileIO file;
    file.Open(image.data(),(Uint32)image.size());
    SnesRom rom;
    if(rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE ||
       !(rom.m_Flags & SNROM_FLAG_ST010) ||
       (rom.m_Flags & SNROM_FLAG_DSP2) || rom.GetSRAMBytes()!=4096) return false;
    SnesSystem system;
    system.SetSnesRom(&rom); system.Reset();
    SNCpuT *cpu=system.GetCpu();
    // RAM is mirrored throughout all physical windows; the port is separate.
    SNCPUWrite8(cpu,0x680000,0xfd); SNCPUWrite8(cpu,0xe81001,0xff);
    SNCPUWrite8(cpu,0x6f0002,7); SNCPUWrite8(cpu,0xef7003,0);
    SNCPUWrite8(cpu,0xe70000,0x01);
    if(SNCPURead8(cpu,0x600000)!=0x80 || SNCPURead8(cpu,0xe80000)!=0xfd) return false;
    SNCPUWrite8(cpu,0x680020,6);
    if(SNCPURead8(cpu,0xef7020)!=6 || SNCPURead8(cpu,0x680010)!=0) return false;
    auto saved=std::make_unique<SnesStateT>();
    system.SaveState(saved.get());
    auto multiply=[&]() {
        SNCPUWrite8(cpu,0xef7021,0x80);
        return SNCPURead8(cpu,0xe80010)==0xd6 && SNCPURead8(cpu,0x680011)==0xff &&
               SNCPURead8(cpu,0x680012)==0xff && SNCPURead8(cpu,0x680013)==0xff &&
               SNCPURead8(cpu,0x680020)==0 && SNCPURead8(cpu,0x680021)==0;
    };
    if(!multiply() || !system.RestoreState(saved.get()) || !multiply()) return false;
    // ROM at the high half is not hidden by the generic SRAM overlay.
    SNCPUWrite8(cpu,0x708000,0x32);
    if(SNCPURead8(cpu,0x708000)!=0x9d || SNCPURead8(cpu,0x680000)!=0xfd) return false;
    auto stWrite=[&](unsigned a, uint16_t v) {
        SNCPUWrite8(cpu,0x680000+a,Uint8(v));
        SNCPUWrite8(cpu,0xe80000+a+1,Uint8(v>>8));
    };
    auto stRead=[&](unsigned a) {
        return unsigned(SNCPURead8(cpu,0x6f0000+a)) |
               (unsigned(SNCPURead8(cpu,0xef0000+a+1))<<8);
    };
    stWrite(0,100); stWrite(2,100); stWrite(0x20,0x8004);
    if(stRead(0x10)!=136 || stRead(0x20)!=0) return false;
    // Driver waypoint transition at zero displacement.
    for(unsigned a=0xc0;a<=0xe0;a+=2) stWrite(a,0);
    stWrite(0xcc,0x8000); stWrite(0xde,0x345); stWrite(0xe0,0x8123);
    stWrite(0x20,0x8005);
    if(stRead(0xc0)!=0x345 || stRead(0xc2)!=0x123 ||
       stRead(0xda)!=0xffff || stRead(0xdc)!=8 || stRead(0x20)!=0) return false;
    // ST011 and ST018 use separate firmware backends and protocol states.
    image.resize(0x80000); header=(SNRomInfoT *)&image[0x7fc0];
    header->RomSize=9;
    CMemFileIO file2; file2.Open(image.data(),(Uint32)image.size());
    SnesRom st011;
    if(st011.LoadRom(&file2)!=Emu::Rom::LOADERROR_NONE ||
       !(st011.m_Flags & SNROM_FLAG_ST011) || (st011.m_Flags & SNROM_FLAG_ST010)) return false;
    system.SetSnesRom(&st011);
    const auto nec=SETATest::NEC();
    if(!system.LoadST011Firmware(nec.data(),nec.size())) return false;
    system.Reset();
    if(SNCPURead8(cpu,0x600001)!=0x80 || SNCPURead8(cpu,0xe00000)!=0x34) return false;
    system.SaveState(saved.get());
    if(SNCPURead8(cpu,0x600000)!=0x12 || SNCPURead8(cpu,0x600001)!=0x84 ||
       SNCPURead8(cpu,0x6807fe)!=0x34 ||
       !system.RestoreState(saved.get()) || SNCPURead8(cpu,0x600000)!=0x12) return false;
    // ST011 RAM is not allowed to trigger ST010 command HLE.
    SNCPUWrite8(cpu,0x680020,4); SNCPUWrite8(cpu,0xe80021,0x80);
    if(SNCPURead8(cpu,0x680020)!=4 || SNCPURead8(cpu,0x680021)!=0x80) return false;
    header->RomType=0xf5; image[0x7fbf]=2;
    CMemFileIO file3; file3.Open(image.data(),(Uint32)image.size());
    SnesRom st018;
    if(st018.LoadRom(&file3)!=Emu::Rom::LOADERROR_NONE ||
       !(st018.m_Flags & SNROM_FLAG_ST018)) return false;
    system.SetSnesRom(&st018);
    const auto arm=SETATest::ARM();
    if(!system.LoadST018Firmware(arm.data(),arm.size())) return false;
    system.Reset();
    if(SNCPURead8(cpu,0x003804)!=0x84) return false;
    SNCPUWrite8(cpu,0x803802,0x42);
    if(SNCPURead8(cpu,0x003804)!=0x85) return false;
    system.SaveState(saved.get());
    if(SNCPURead8(cpu,0x803800)!=0x43 || !system.RestoreState(saved.get()) ||
       SNCPURead8(cpu,0x003800)!=0x43) return false;
    SNCPUWrite8(cpu,0x003804,1);
    if(SNCPURead8(cpu,0x803804)!=0) return false;
    SNCPUWrite8(cpu,0x803804,0);
    if(SNCPURead8(cpu,0x003804)!=0x84) return false;
    system.SetSnesRom(NULL);
    return true;
}

static bool CheckDSP3Bus()
{
    auto image=BuildSelfTestRom();
    image.resize(0x100000,0);
    image[0]=0xa6;
    auto *header=(SNRomInfoT *)&image[0x7fc0];
    memset(header->Title,' ',sizeof(header->Title));
    const unsigned char title[]={'S','D',0xb6,0xde,0xdd,0xc0,0xde,0xd1,'G','X'};
    memcpy(header->Title,title,sizeof(title));
    header->RomType=5;header->RomSize=10;header->SRAMSize=3;
    CMemFileIO file;file.Open(image.data(),(Uint32)image.size());
    SnesRom rom;
    if(rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE ||
       !(rom.m_Flags&SNROM_FLAG_DSP3) || (rom.m_Flags&SNROM_FLAG_DSP1)) return false;
    SnesSystem system;
    system.SetSnesRom(&rom);system.Reset();
    SNCpuT *cpu=system.GetCpu();
    auto w=[&](unsigned n){SNCPUWrite8(cpu,0x208000,Uint8(n));};
    auto ww=[&](unsigned n){w(n);SNCPUWrite8(cpu,0xbfbfff,Uint8(n>>8));};
    auto r=[&](){return unsigned(SNCPURead8(cpu,0xa08000));};
    auto sr=[&](){return SNCPURead8(cpu,0x3fffff);};
    if(sr()!=0x84 || SNCPURead8(cpu,0xc08000)!=0xa6) return false;
    SNCPUWrite8(cpu,0xa0c000,0x27);if(sr()!=0x84)return false;
    w(0x38);ww(2);ww(2);
    if(sr()!=0xc0)return false;
    ww(0x0828);w(1);
    if(sr()!=0xd0)return false;
    auto saved=std::make_unique<SnesStateT>();
    system.GetSRAM()[7]=0x62;system.SaveState(saved.get());
    auto finish=[&](){
        w(0);
        return sr()==0x80&&r()==0x41&&sr()==0x90&&r()==0&&
               r()==0x42&&r()==0&&sr()==0x84;
    };
    if(!finish() || !system.RestoreState(saved.get()) || system.GetSRAM()[7]!=0x62 ||
       !finish()) return false;
    saved->SRam[SNStateDSP3Offset]^=1;
    if(system.RestoreState(saved.get()))return false;
    system.SoftReset();if(sr()!=0x84)return false;
    system.SetSnesRom(NULL);
    return true;
}

static bool CheckSPC7110Bus()
{
    const auto boot=BuildSelfTestRom();
    // Both non-RTC board sizes and the larger RTC cartridge.
    for(unsigned dataBanks: {1u,2u,4u}) {
        std::vector<uint8_t> image((1+dataBanks)<<20,0);
        memcpy(image.data()+0x8000,boot.data(),boot.size());
        auto *header=(SNRomInfoT *)&image[0xffc0];
        memset(header->Title,' ',sizeof(header->Title));
        memcpy(header->Title,"SPC7110 SYNTHETIC",17);
        header->RomMakeup=0x3a;header->RomType=dataBanks==4?0xf9:0xf5;
        header->RomSize=dataBanks==1?11:dataBanks==2?12:13;
        header->SRAMSize=3;
        image[0xffbf]=0;
        for(unsigned b=0;b<dataBanks;++b) image[((1+b)<<20)+0x500]=uint8_t(0x41+b);
        const uint8_t compressed[]={0x68,0x91,0x36,0x15,0xf8,0xbf,0x42,0x35,0x2f,0x67,0x3d,0xb7,0xaa,0x05,0xb4,0xf7,
            0x70,0x7a,0x26,0x20,0xea,0x58,0x2c,0x09,0x61,0x00,0xc5,0x00,0x8c,0x6f,0xff,0xd1,0x42,0x9d,0xee,0x7f,
            0x72,0x87,0xdf,0xd6,0x5f,0x92,0x65,0,0};
        image[0x100002]=1;
        memcpy(image.data()+0x100100,compressed,sizeof compressed);
        CMemFileIO file;file.Open(image.data(),Uint32(image.size()));
        SnesRom rom;if(rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE||
            !(rom.m_Flags&SNROM_FLAG_SPC7110)||(rom.m_Flags&SNROM_FLAG_ST018)||
            bool(rom.m_Flags&SNROM_FLAG_SPC7110_RTC)!=(dataBanks==4)||
            rom.m_eMapping!=SNROM_MAPPING_HIROM||rom.GetSRAMBytes()!=8192) return false;
        SnesSystem system;system.SetSnesRom(&rom);system.Reset();
        SNCpuT *cpu=system.GetCpu();
        auto w=[&](unsigned a,unsigned v){SNCPUWrite8(cpu,a,Uint8(v));};
        auto r=[&](unsigned a){return SNCPURead8(cpu,a);};
        if(r(0xc08000)!=0x78||r(0x008000)!=0x78||r(0x808000)!=0x78||
           system.GetSRAMBytes()!=8192+(dataBanks==4?24:0))return false;
        if(r(0xd00500)!=0x41||r(0xe00500)!=0x41+(1%dataBanks)||r(0xf00500)!=0x41+(2%dataBanks))return false;
        w(0x804831,3);
        if(r(0xd00500)!=0x41+3%dataBanks)return false;
        w(0x006003,0x11);if(system.GetSRAM()[3]!=0)return false;
        w(0x004830,0x80);w(0x306003,0x75);
        if(r(0x806003)!=0x75)return false;
        w(0x804830,0);w(0x006003,0x55);
        if(system.GetSRAM()[3]!=0x75)return false;
        w(0x004809,64);w(0x004806,0);
        if(r(0x80480c)!=0x80||r(0x00480c)!=0)return false;
        if(r(0x004800)!='T'||r(0x500000)!='e'||r(0x50ffff)!='s')return false;
        auto state=std::make_unique<SnesStateT>();system.SaveState(state.get());
        if(r(0x804800)!='t'||r(0x4800)!='1')return false;
        w(0x4831,0);w(0x4830,0x80);w(0x6003,0x33);
        if(!system.RestoreState(state.get())||r(0xd00500)!=0x41+3%dataBanks||
            r(0x4800)!='t'||r(0x500001)!='1'||system.GetSRAM()[3]!=0x75)return false;
        // The fixed-address and incrementing DMA paths must consume a fresh
        // decompressed byte per bus read rather than repeat the first byte.
        const char expected[]="Test123.ABCDABCD";
        for(unsigned fixed: {0u,1u}) {
            w(0x4809,sizeof(expected)-1);w(0x480a,0);w(0x4806,0);
            w(0x2100,0x80);w(0x2115,0x80);w(0x2116,0);w(0x2117,0);
            w(0x4300,fixed?9:1);w(0x4301,0x18);
            w(0x4302,0);w(0x4303,fixed?0x48:0);w(0x4304,fixed?0:0x50);
            w(0x4305,sizeof(expected)-1);w(0x4306,0);w(0x420b,1);
            Emu::SysInputT input={};
            system.ExecuteFrame(&input,NULL,NULL,Emu::System::MODE_ACCURATEDETERMINISTIC);
            if(memcmp(system.GetPPU()->GetVramPtr(0),expected,sizeof(expected)-1) ||
               r(0x4809)!=0||r(0x480a)!=0) return false;
        }
        state->SRam[SNES_SRAMSIZE-4096]^=1;
        if(system.RestoreState(state.get()))return false;
        if(dataBanks==4) {
            w(0x4840,1);w(0x4841,3);w(0x4841,10);w(0x4841,6);w(0x4841,2);w(0x4840,0);
            w(0x4840,1);w(0x4841,12);w(0x4841,10);
            if(r(0x4842)!=0x80||r(0x4841)!=6)return false;
            system.SaveState(state.get());
            if(r(0x4841)!=2||!system.RestoreState(state.get())||r(0x4841)!=2)return false;
            w(0x4840,0);system.SoftReset();
            w(0x4840,1);w(0x4841,12);w(0x4841,10);
            if(r(0x4841)!=6||r(0x4841)!=2)return false;
            w(0x4840,0);
            std::vector<uint8_t> battery(system.GetSRAMData(),system.GetSRAMData()+system.GetSRAMBytes());
            system.SetSnesRom(NULL);system.SetSnesRom(&rom);system.Reset();
            memcpy(system.GetSRAMData(),battery.data(),battery.size());
            w(0x4840,1);w(0x4841,12);w(0x4841,10);
            if(r(0x4841)!=6||r(0x4841)!=2)return false;
        }
        system.SoftReset();if(r(0xd00500)!=0x41||r(0x4830)!=0)return false;
        system.SetSnesRom(NULL);
    }
    return true;
}

static bool CheckDSP4Bus()
{
    // The synthetic cart deliberately selects the real DSP-4 map. No
    // game or chip firmware is checked into the test suite.
    std::vector<uint8_t> image = BuildSelfTestRom();
    SNRomInfoT *header = (SNRomInfoT *)&image[0x7FC0];
    memset(header->Title, ' ', sizeof(header->Title));
    memcpy(header->Title, "TOP GEAR 3000", 13);
    header->RomType = 3;
    header->SRAMSize = 3; // exercise real battery SRAM alongside the chip blob
    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());
    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE ||
        !(rom.m_Flags & SNROM_FLAG_DSP4)) return false;
    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();
    SNCpuT *cpu = system.GetCpu();
    auto write = [&](Uint16 v) {
        SNCPUWrite8(cpu,0x308000,Uint8(v));
        SNCPUWrite8(cpu,0xbfbfff,Uint8(v>>8));
    };
    auto read = [&]() -> Uint16 {
        Uint16 low = SNCPURead8(cpu,0xb08000);
        Uint16 high = SNCPURead8(cpu,0x3f9fff);
        return low | (high << 8);
    };
    if (SNCPURead8(cpu,0x30c000)!=0x80) return false;
    SNCPUWrite8(cpu,0x308000,0x14);
    if (SNCPURead8(cpu,0xbfc000)!=0x90) return false;
    SNCPUWrite8(cpu,0xbfbfff,0);
    if (SNCPURead8(cpu,0x30c000)!=0x80 ||
        SNCPURead8(cpu,0xb08000)!=0 ||
        SNCPURead8(cpu,0x30ffff)!=0x90 ||
        SNCPURead8(cpu,0x3f9fff)!=4 ||
        read()!=0xffff) return false;
    write(0); write(100); write(3);
    if (read()!=300 || read()!=0) return false;
    // Save in both halves of a word, with a command and its output pending.
    // The core must reject old/incomplete or damaged snapshots atomically.
    auto saved = std::make_unique<SnesStateT>();
    auto corrupt = std::make_unique<SnesStateT>();
    auto current = std::make_unique<SnesStateT>();
    system.GetSRAM()[0] = 0x57;
    system.GetSRAM()[SNStateDSP4Offset] = 0xA4; // unused, never receives chip bytes
    write(0); write(0x1234);
    SNCPUWrite8(cpu, 0x308000, 0x02);
    system.SaveState(saved.get());
    if (memcmp(saved->SRam + SNStateDSP4Offset, "DSP4", 4) ||
        saved->SRam[0] != 0x57) return false;
    SNCPUWrite8(cpu, 0xbfbfff, 0x01);
    Uint16 lo = read(), hi = read();
    system.GetSRAM()[0] = 0x99;
    if (!system.RestoreState(saved.get()) ||
        system.GetSRAM()[0] != 0x57 ||
        system.GetSRAM()[SNStateDSP4Offset] != 0xA4 ||
        SNCPURead8(cpu,0x30c000)!=0x90) return false;
    SNCPUWrite8(cpu, 0xbfbfff, 0x01);
    Uint16 firstByte = SNCPURead8(cpu,0xb08000);
    system.SaveState(saved.get());
    Uint16 secondByte = SNCPURead8(cpu,0x3f9fff);
    if ((firstByte | (secondByte << 8)) != lo || read() != hi) return false;
    if (!system.RestoreState(saved.get()) ||
        SNCPURead8(cpu,0x30c000)!=0x90) return false;
    system.SaveState(current.get());
    *corrupt = *saved;
    memset(corrupt->SRam + SNStateDSP4Offset, 0, SNDSP4::StateBytes);
    corrupt->Ram[0] ^= 0xff;
    if (system.RestoreState(corrupt.get())) return false;
    system.SaveState(corrupt.get());
    if (memcmp(current.get(), corrupt.get(), sizeof(SnesStateT)) ||
        SNCPURead8(cpu,0x3f9fff)!=secondByte || read()!=hi) return false;
    puts("DSP-4 complete system save/restore: half input/output, SRAM, legacy reject PASS");
    // A fixed A-bus address can be a streaming cartridge register, not
    // a constant. Transfer a full multiply result to CGRAM using the real
    // MDMA controller and DSP-4 mapping, including both fixed-address modes.
    for (unsigned mode : {0x08u, 0x0au, 0x0eu, 0x18u, 0x1au, 0x1eu})
    {
        write(0); write(0x1234); write(0x0102);
        SnesPPU *ppu = system.GetPPU();
        ppu->Write8(0x2100, 0x80);
        ppu->Write8(0x2121, 0);
        SnesDMAC dma;
        dma.SetCPU(cpu);
        dma.SetPPU(ppu);
        dma.SetVideoLine(225);
        dma.Write8(0,0,Uint8(mode));
        dma.Write8(0,1,0x22);
        dma.Write8(0,2,0);
        dma.Write8(0,3,0x80);
        dma.Write8(0,4,0x30);
        dma.Write8(0,5,4);
        dma.Write8(0,6,0);
        cpu->Cycles = 1000;
        dma.SetMDMAEnable(1);
        dma.ProcessMDMA();
        const Uint32 product = 0x1234u * 0x0102u;
        if (dma.GetMDMAEnable() || ppu->GetCGData()[0] != (product & 0x7fffu) ||
            ppu->GetCGData()[1] != ((product >> 16) & 0x7fffu)) {
            fprintf(stderr, "DSP-4 fixed DMA mode %02X: CGRAM %04X/%04X\n",
                    mode, ppu->GetCGData()[0], ppu->GetCGData()[1]);
            return false;
        }
    }
    puts("DSP-4 fixed-address DMA stream into CGRAM: PASS");
    // SR writes are ignored; changing cartridge clears partial commands.
    SNCPUWrite8(cpu,0x30ffff,0x99);
    if (SNCPURead8(cpu,0xbfc000)!=0x80) return false;
    SNCPUWrite8(cpu,0x308000,0x11);
    system.SetSnesRom(NULL);
    system.SetSnesRom(&rom);
    system.Reset();
    if (read()!=0xffff || SNCPURead8(cpu,0x30c000)!=0x80) return false;
    puts("DSP-4 integrated mapper, mirrored bus, direct HLE, unload: PASS");
    return true;
}

// A masked IRQ must wake WAI twice on the same scanline when software
// changes H compare after the first match. Static line-start scheduling
// loses the second event; raster palette DMA then runs on the wrong line.
static bool CheckDSP4RasterIRQ()
{
    auto image = BuildSelfTestRom();
    auto *header = reinterpret_cast<SNRomInfoT *>(&image[0x7FC0]);
    memset(header->Title, ' ', sizeof(header->Title));
    memcpy(header->Title, "TOP GEAR 3000", 13);
    header->RomType = 3;
    const Uint8 code[] = {
        0x78,                         // SEI: IRQ wakes WAI without vectoring
        0xa9, 0x32, 0x8d, 0x07, 0x42, // HTIME = 50
        0x9c, 0x08, 0x42,
        0xa9, 0x64, 0x8d, 0x09, 0x42, // VTIME = 100
        0x9c, 0x0a, 0x42,
        0xa9, 0x30, 0x8d, 0x00, 0x42, // V+H IRQ
        0xcb,                         // wait for H=50,V=100
        0xad, 0x11, 0x42,             // acknowledge TIMEUP
        0xa9, 0xff, 0x8d, 0x07, 0x42, // HTIME = 255, later on same line
        0xcb,                         // must wake this line, not next frame
        0xad, 0x11, 0x42,
        0xad, 0x37, 0x21,             // latch beam counters
        0xad, 0x3d, 0x21, 0x85, 0x00, // record V counter low byte
        0xa9, 0x5a, 0x85, 0x01,       // completion marker
        0xdb                          // STP
    };
    memcpy(image.data(), code, sizeof(code));
    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());
    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE ||
        !(rom.m_Flags & SNROM_FLAG_DSP4)) return false;
    Options options;
    options.Frames = 1;
    options.Video = false;
    // Exercise the complete DSP-4 save/restore path.
    auto initial = std::make_unique<SnesStateT>();
    std::string error;
    if (!PrepareInitialState(rom, options, initial.get(), &error)) return false;
    RunResult result = RunOnce(rom, options, *initial, InputMovie{}, nullptr, nullptr, &error);
    if (!error.empty() || result.Records.size() != 1 ||
        result.FinalState->Ram[0] != 100 || result.FinalState->Ram[1] != 0x5a)
    {
        fprintf(stderr, "DSP-4 same-line IRQ: %s V=%u, completion=%02X\n",
                error.c_str(), result.FinalState->Ram[0], result.FinalState->Ram[1]);
        return false;
    }
    puts("DSP-4 same-line timer rearm and restored ROM Lab: PASS");
    return true;
}

// Plain and Super FX carts can reprogram a compare just like any other
// cartridge. The marker and latched V counter prove the second WAI woke in
// this frame, on the same line, instead of waiting an entire field.
static bool CheckGenericRasterIRQ()
{
    const Uint8 horizontal[] = {
        0x78,
        0xa9, 50, 0x8d, 0x07, 0x42, 0x9c, 0x08, 0x42,
        0xa9, 100, 0x8d, 0x09, 0x42, 0x9c, 0x0a, 0x42,
        0xa9, 0x30, 0x8d, 0x00, 0x42,
        0xcb, 0xad, 0x11, 0x42,
        0xa9, 248, 0x8d, 0x07, 0x42,
        0xcb, 0xad, 0x11, 0x42,
        0xad, 0x37, 0x21, 0xad, 0x3d, 0x21, 0x85, 0x00,
        0xa9, 0x5a, 0x85, 0x01, 0xdb
    };
    const Uint8 vertical[] = {
        0x78,
        0xa9, 100, 0x8d, 0x09, 0x42, 0x9c, 0x0a, 0x42,
        0xa9, 0x20, 0x8d, 0x00, 0x42,
        0xcb, 0xad, 0x11, 0x42,
        0x9c, 0x00, 0x42,
        0xa9, 0x20, 0x8d, 0x00, 0x42,
        0xcb, 0xad, 0x11, 0x42,
        0xad, 0x37, 0x21, 0xad, 0x3d, 0x21, 0x85, 0x00,
        0xa9, 0x5a, 0x85, 0x01, 0xdb
    };
    for (unsigned cart = 0; cart < 2; ++cart)
        for (unsigned mode = 0; mode < 2; ++mode)
        {
            auto image = BuildSelfTestRom();
            auto *header = reinterpret_cast<SNRomInfoT *>(&image[0x7FC0]);
            header->RomType = cart ? 0x13 : 0;
            memcpy(image.data(), mode ? vertical : horizontal,
                   mode ? sizeof(vertical) : sizeof(horizontal));
            CMemFileIO file;
            file.Open(image.data(), (Uint32)image.size());
            SnesRom rom;
            if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE ||
                bool(rom.m_Flags & SNROM_FLAG_SUPERFX) != bool(cart)) return false;
            Options options;
            options.Frames = 1;
            options.Video = false;
            auto initial = std::make_unique<SnesStateT>();
            std::string error;
            if (!PrepareInitialState(rom, options, initial.get(), &error)) return false;
            RunResult result = RunOnce(rom, options, *initial, InputMovie{},
                                       nullptr, nullptr, &error);
            if (!error.empty() || result.Records.size() != 1 ||
                result.FinalState->Ram[0] != 100 || result.FinalState->Ram[1] != 0x5a)
            {
                fprintf(stderr, "Generic raster IRQ cart=%u mode=%u V=%u marker=%02X: %s\n",
                        cart, mode, result.FinalState->Ram[0],
                        result.FinalState->Ram[1], error.c_str());
                return false;
            }
        }
    puts("Plain and Super FX same-line H/V timer rearm: PASS (4 cases)");
    return true;
}

static bool CheckExHiRomSramMirrors()
{
    std::vector<uint8_t> image(0x600000, 0xFF);
    SNRomInfoT *header = (SNRomInfoT *)&image[0x40FFC0];
    memset(header, 0, sizeof(*header));
    memset(header->Title, ' ', sizeof(header->Title));
    memcpy(header->Title, "ROMLAB EXHI SRAM", 17);
    header->RomMakeup = 0x35;
    header->RomType = 0x02;
    header->RomSize = 0x0D;
    header->SRAMSize = 0x03;
    header->Country = 1;
    header->License = 0x33;
    header->Checksum = 0x3456;
    header->InverseChecksum = (uint16_t)~header->Checksum;

    /* CPU $00:FF00 and its reset vector both live in the extended half. */
    image[0x40FF00] = 0x78; // SEI
    image[0x40FF01] = 0x80; // BRA -2
    image[0x40FF02] = 0xFE;
    image[0x40FFFC] = 0x00;
    image[0x40FFFD] = 0xFF;

    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());
    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE ||
        rom.m_eMapping != SNROM_MAPPING_EXHIROM)
        return false;

    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();
    if (system.GetSRAMBytes() != 8192)
        return false;

    /* Mesen's compatibility map exposes the strict $80-$BF window and the
       $20-$3F mirror used by expanded translations. Both must reach the
       same physical SRAM byte. */
    SNCPUWrite8(system.GetCpu(), 0x307808, 0x5A);
    if (SNCPURead8(system.GetCpu(), 0xB07808) != 0x5A ||
        system.GetSRAMData()[0x1808] != 0x5A)
        return false;
    SNCPUWrite8(system.GetCpu(), 0xB07FFF, 0xA5);
    return SNCPURead8(system.GetCpu(), 0x307FFF) == 0xA5;
}

static bool CheckSRAM128KBoardMap()
{
    std::vector<uint8_t> image(0x400000, 0xFF);
    image[0x0000] = 0x78; // SEI

    SNRomInfoT *header = (SNRomInfoT *)&image[0x7FC0];
    memset(header, 0, sizeof(*header));
    memset(header->Title, ' ', sizeof(header->Title));
    memcpy(header->Title, "RPG-TCOOL 2", 11);
    header->RomMakeup = 0x20;
    header->RomType = 0x02;
    header->RomSize = 0x0C;
    header->SRAMSize = 7; // 1 Mbit = 128 KiB
    header->Country = 1;
    header->License = 0x33;
    header->Checksum = 0x2468;
    header->InverseChecksum = (uint16_t)~header->Checksum;
    image[0x7FFC] = 0x00;
    image[0x7FFD] = 0x80;

    /* These low-half addresses must remain ROM on the special board. */
    image[0x3A0123] = 0xC7; // CPU $74:0123
    image[0x380456] = 0xD9; // CPU $F0:0456

    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());
    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE ||
        !(rom.m_Flags & SNROM_FLAG_SRAM128K_SPECIAL))
        return false;

    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();

    if (system.GetSRAMBytes() != 0x20000)
        return false;

    memset(system.GetSRAMData(), 0, SNES_SRAMSIZE);

    SNCPUWrite8(system.GetCpu(), 0x700123, 0x11);
    SNCPUWrite8(system.GetCpu(), 0x710123, 0x22);
    SNCPUWrite8(system.GetCpu(), 0x720123, 0x33);
    SNCPUWrite8(system.GetCpu(), 0x730123, 0x44);

    if (system.GetSRAMData()[0x00123] != 0x11 ||
        system.GetSRAMData()[0x08123] != 0x22 ||
        system.GetSRAMData()[0x10123] != 0x33 ||
        system.GetSRAMData()[0x18123] != 0x44)
        return false;

    /* Adjacent 64-KiB windows overlap by 32 KiB. */
    SNCPUWrite8(system.GetCpu(), 0x709000, 0x5A);
    if (SNCPURead8(system.GetCpu(), 0x711000) != 0x5A)
        return false;

    /* Unlike generic LoROM SRAM decode, these regions are ROM. */
    if (SNCPURead8(system.GetCpu(), 0x740123) != 0xC7 ||
        SNCPURead8(system.GetCpu(), 0xF00456) != 0xD9)
        return false;

    return true;
}

static bool CheckDezaemonStandardSramMap()
{
    std::vector<uint8_t> image(0x200000, 0xFF);

    SNRomInfoT *header = (SNRomInfoT *)&image[0x7FC0];
    memset(header, 0, sizeof(*header));
    memset(header->Title, ' ', sizeof(header->Title));
    memcpy(header->Title, "DEZAEMON  ", 10);
    header->RomMakeup = 0x20;
    header->RomType = 0x02;
    header->RomSize = 0x0B;
    header->SRAMSize = 7; // 128 KiB
    header->Country = 1;
    header->License = 0x33;
    header->Checksum = 0x2D5A;
    header->InverseChecksum = (uint16_t)~header->Checksum;
    image[0x7FFC] = 0x00;
    image[0x7FFD] = 0x80;

    /* Standard LoROM keeps the upper half as ROM even on 128-KiB SRAM carts. */
    image[0x180123] = 0xC3;

    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());
    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE ||
        rom.m_eMapping != SNROM_MAPPING_LOROM ||
        (rom.m_Flags & SNROM_FLAG_SRAM128K_SPECIAL))
        return false;

    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();
    if (system.GetSRAMBytes() != 0x20000)
        return false;

    memset(system.GetSRAMData(), 0, SNES_SRAMSIZE);

    /* Four 32-KiB slices span the physical 128 KiB, then repeat. */
    SNCPUWrite8(system.GetCpu(), 0x700123, 0x11);
    SNCPUWrite8(system.GetCpu(), 0x710123, 0x22);
    SNCPUWrite8(system.GetCpu(), 0x720123, 0x33);
    SNCPUWrite8(system.GetCpu(), 0x730123, 0x44);
    if (system.GetSRAMData()[0x00123] != 0x11 ||
        system.GetSRAMData()[0x08123] != 0x22 ||
        system.GetSRAMData()[0x10123] != 0x33 ||
        system.GetSRAMData()[0x18123] != 0x44)
        return false;

    /* $74 repeats the first 32-KiB slice, and the $F0 mirror starts there too. */
    if (SNCPURead8(system.GetCpu(), 0x740123) != 0x11 ||
        SNCPURead8(system.GetCpu(), 0xF00123) != 0x11)
        return false;

    /* Upper halves remain cartridge ROM, unlike the old dead Dezaemon hack. */
    if (SNCPURead8(system.GetCpu(), 0x708123) != 0xC3 ||
        SNCPURead8(system.GetCpu(), 0xF08123) != 0xC3)
        return false;

    return true;
}

static bool CheckNoMAD1Map()
{
    std::vector<uint8_t> image(0x200000, 0xFF);
    SNRomInfoT *header = (SNRomInfoT *)&image[0x7FC0];
    memset(header, 0, sizeof(*header));
    memset(header->Title, ' ', sizeof(header->Title));
    memcpy(header->Title, "WANDERERS FROM YS", 17);
    header->RomMakeup = 0x20;
    header->RomType = 0x02;
    header->RomSize = 0x0B;
    header->SRAMSize = 3; // 8 KiB
    header->Country = 1;
    header->License = 0x33;
    header->Checksum = 0x7953;
    header->InverseChecksum = (uint16_t)~header->Checksum;
    image[0x7FFC] = 0x00;
    image[0x7FFD] = 0x80;

    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());
    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE ||
        !(rom.m_Flags & SNROM_FLAG_NOMAD1))
        return false;

    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();
    if (system.GetSRAMBytes() != 0x2000)
        return false;

    memset(system.GetSRAMData(), 0, SNES_SRAMSIZE);

    /* Exactly 2 MiB deliberately bypasses Revive's generic small-ROM
       full-bank SRAM compatibility path. This write succeeds only because
       the explicit NoMAD1 board overlay owns the upper half of bank $70. */
    SNCPUWrite8(system.GetCpu(), 0x708123, 0xA5);
    if (system.GetSRAMData()[0x0123] != 0xA5 ||
        SNCPURead8(system.GetCpu(), 0xF08123) != 0xA5)
        return false;

    /* $7E/$7F remain WRAM because the system map overrides cartridge decode. */
    SNCPUWrite8(system.GetCpu(), 0x7E8123, 0x5C);
    if (system.GetSRAMData()[0x0123] != 0xA5 ||
        SNCPURead8(system.GetCpu(), 0x7E8123) != 0x5C)
        return false;

    return true;
}

static bool CheckSDD1MapAndSpeed()
{
    SNSDD1 chip;
    chip.ClearMapDirty();
    chip.WriteReg(0x4804, chip.BankSegment(0));
    if (chip.MapDirty()) return false;
    chip.WriteReg(0x4804, 5);
    chip.WriteReg(0x4804, 5);
    if (!chip.MapDirty()) return false; // repeated write cannot cancel a change
    chip.ClearMapDirty();
    chip.WriteReg(0x4800, 0xFF);
    chip.WriteReg(0x4801, 0xA5);
    if (chip.MapDirty() || !chip.DmaEnabled(0) || chip.DmaEnabled(1))
        return false;

    std::vector<uint8_t> image = BuildSelfTestRom();
    image.resize(0x600000, 0xFF);
    SNRomInfoT *header = (SNRomInfoT *)&image[0x7FC0];
    header->RomMakeup = 0x32;
    header->RomType = 0x45;
    header->RomSize = 0x0D;
    for (Uint32 segment = 0; segment < 6; segment++)
        for (Uint32 page = 0; page < 128; page++)
            image[segment * 0x100000 + page * SNCPU_BANK_SIZE + 0x100] =
                (Uint8)(segment * 37 + page);

    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());
    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE ||
        !(rom.m_Flags & SNROM_FLAG_SDD1)) return false;
    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();
    SNCpuT *cpu = system.GetCpu();
    Uint8 expectedSegments[4] = { 0, 1, 2, 3 };
    for (Uint32 fast = 0; fast < 2; fast++)
    {
        SNCPUWrite8(cpu, 0x420D, (Uint8)fast);
        for (Uint32 group = 0; group < 4; group++)
        {
            Uint8 segment = (Uint8)(fast ? group : 5 - group);
            SNCPUWrite8(cpu, 0x4804 + group, segment);
            SNCPUWrite8(cpu, 0x4804 + group, segment);
            expectedSegments[group] = segment;
            for (Uint32 checkGroup = 0; checkGroup < 4; checkGroup++)
            {
                for (Uint32 page = 0; page < 128; page++)
                {
                    Uint32 address = 0xC00000 + checkGroup * 0x100000 +
                                     page * SNCPU_BANK_SIZE + 0x100;
                    if (SNCPURead8(cpu, address) !=
                            (Uint8)(expectedSegments[checkGroup] * 37 + page) ||
                        cpu->Bank[address >> SNCPU_BANK_SHIFT].uBankCycle !=
                            (fast ? SNCPU_CYCLE_FAST : SNCPU_CYCLE_SLOW))
                        return false;
                }
            }
        }
    }
    SNCPUWrite8(cpu, 0x4804, 5);
    system.Reset();
    for (Uint32 group = 0; group < 4; group++)
    {
        SNCPUWrite8(cpu, 0x4804 + group, (Uint8)group);
        for (Uint32 page = 0; page < 128; page++)
        {
            Uint32 address = 0xC00000 + group * 0x100000 +
                             page * SNCPU_BANK_SIZE + 0x100;
            if (SNCPURead8(cpu, address) != (Uint8)(group * 37 + page) ||
                cpu->Bank[address >> SNCPU_BANK_SHIFT].uBankCycle != SNCPU_CYCLE_SLOW)
                return false;
        }
    }
    return true;
}

static bool CheckSuperScopeBeamLatch()
{
    std::vector<uint8_t> image = BuildSelfTestRom();
    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());

    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE)
        return false;

    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();

    Emu::SysInputT input;
    for (size_t i = 0; i < EMUSYS_DEVICE_NUM; ++i)
        input.uPad[i] = EMUSYS_DEVICE_DISCONNECTED;
    input.uPad[4] = EMUSYS_SNES_SPECIAL_SUPERSCOPE;
    /* X=255 fires at (255+24)*4 = 1116 master clocks, inside HBlank.
       This validates that the optical event survives the HDMA/CPU boundary. */
    input.uPad[2] = 255u | (77u << 8);
    input.uPad[3] = 0;

    system.ExecuteFrame(&input, NULL, NULL,
                        Emu::System::MODE_ACCURATEDETERMINISTIC);

    SnesPPU *ppu = system.GetPPU();
    Uint8 stat = ppu->Read8(0x213F, 0, FALSE);
    if (!(stat & 0x40))
        return false;

    Uint16 h = ppu->Read8(0x213C);
    h |= (Uint16)(ppu->Read8(0x213C) & 1u) << 8;
    Uint16 v = ppu->Read8(0x213D);
    v |= (Uint16)(ppu->Read8(0x213D) & 1u) << 8;

    return h == 255u + SNES_SUPERSCOPE_SENSOR_OFFSET_DOTS && v == 77u;
}

static bool CheckJustifierBeamLatch()
{
    std::vector<uint8_t> image = BuildSelfTestRom();
    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());

    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE)
        return false;

    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();

    Emu::SysInputT input;
    for (size_t i = 0; i < EMUSYS_DEVICE_NUM; ++i)
        input.uPad[i] = EMUSYS_DEVICE_DISCONNECTED;
    input.uPad[4] = EMUSYS_SNES_SPECIAL_JUSTIFIER;
    input.uPad[2] = 200u | (91u << 8);
    input.uPad[1] = (Uint16)(0xFFF0u | EMUSYS_SNES_JUSTIFIER1_TRIGGER);

    system.ExecuteFrame(&input, NULL, NULL,
                        Emu::System::MODE_ACCURATEDETERMINISTIC);

    SnesPPU *ppu = system.GetPPU();
    Uint8 stat = ppu->Read8(0x213F, 0, FALSE);
    if (!(stat & 0x40))
        return false;

    Uint16 h = ppu->Read8(0x213C);
    h |= (Uint16)(ppu->Read8(0x213C) & 1u) << 8;
    Uint16 v = ppu->Read8(0x213D);
    v |= (Uint16)(ppu->Read8(0x213D) & 1u) << 8;

    return h == 200u + SNES_SUPERSCOPE_SENSOR_OFFSET_DOTS && v == 91u;
}

/* HDMA can keep the same world row while fine X changes between lines.
   Compare warm masks with a fresh decode; this failed before FETCHPAL was
   consumed by the indexed renderer. */
static bool CheckBGFineXRendering()
{
    unsigned cases = 0;
    for (unsigned mode : {1u, 5u})
    for (unsigned large : {0u, 1u})
    {
        std::vector<uint8_t> expected;
        for (unsigned cold = 0; cold < 2; ++cold)
        {
            SnesPPU ppu;
            SnesPPURender render{};
            render.SetPPU(&ppu);
            ppu.SetPPURender(&render);
            ppu.Reset();
            uint32_t seed = 0xF1E65816;
            for (unsigned i = 0; i < SNESPPU_VRAM_NUMWORDS; ++i)
            {
                seed = seed * 1664525u + 1013904223u;
                *ppu.GetVramPtr(i) = (Uint16)(seed >> 16);
            }
            for (unsigned i = 0; i < 256; ++i)
                ppu.GetCGData()[i] = (Uint16)((i * 317u) & 0x7FFFu);
            render.UpdateVRAMRange(0, SNESPPU_VRAM_NUMWORDS);
            auto *regs = const_cast<SnesPPURegsT *>(ppu.GetRegs());
            regs->inidisp = 15;
            regs->bgmode = (Uint8)(mode | (large ? 0x30u : 0));
            regs->bg1sc = 0xC3;
            regs->bg2sc = 0xE3;
            regs->bg12nba = 0x40;
            regs->tm = regs->ts = 3;
            regs->cgwsel = 2;
            regs->cgadsub = 0x63;
            CRenderSurface surface;
            surface.Alloc(256, 224, PixelFormatGetByEnum(PIXELFORMAT_RGBA8));
            render.BeginRender(&surface);
            for (unsigned line = 1; line <= 224; ++line)
            {
                regs->bg1hofs.w = (Uint16)((line / 32u) * 8u + (line & 7u));
                regs->bg2hofs.w = (Uint16)((1023u - line) & 1023u);
                regs->bg1vofs.w = (Uint16)((13u - line) & 1023u);
                regs->bg2vofs.w = (Uint16)((19u - line) & 1023u);
                if (cold) render.UpdateVRAMRange(0, SNESPPU_VRAM_NUMWORDS);
                render.RenderLine((Int32)line);
                auto *pixels = surface.GetLinePtr((Int32)line - 1);
                if (!cold) expected.insert(expected.end(), pixels, pixels + 1024);
                else if (memcmp(expected.data() + (line - 1u) * 1024u, pixels, 1024))
                {
                    fprintf(stderr, "BG fine X diverged: mode=%u large=%u line=%u\n", mode, large, line);
                    render.EndRender();
                    return false;
                }
            }
            render.EndRender();
        }
        ++cases;
    }
    printf("BG fine X renderer: PASS (%u scenes; fixed world Y, HDMA scroll, opacity, priority, main/sub)\n", cases);
    return true;
}

/* Compare a moving synthetic PPU scene with a cold renderer on every line.
   No ROM, timing, or host-performance assumption is involved. */
static bool CheckBGScrollRendering()
{
    for (unsigned mode : {0u, 1u, 3u, 5u})
    for (unsigned large : {0u, 1u})
    for (unsigned maps : {0u, 1u, 2u, 3u})
    {
        std::vector<uint8_t> expected;
        for (unsigned cold = 0; cold < 2; ++cold)
        {
            SnesPPU ppu;
            SnesPPURender render{};
            render.SetPPU(&ppu);
            ppu.SetPPURender(&render);
            ppu.Reset();
            uint32_t seed = 0x65816;
            for (unsigned i = 0; i < SNESPPU_VRAM_NUMWORDS; ++i)
            {
                seed = seed * 1664525u + 1013904223u;
                *ppu.GetVramPtr(i) = (Uint16)(seed >> 16);
            }
            for (unsigned i = 0; i < 256; ++i)
                ppu.GetCGData()[i] = (Uint16)((i * 317u) & 0x7FFFu);
            render.UpdateVRAMRange(0, SNESPPU_VRAM_NUMWORDS);
            SnesPPURegsT *regs = const_cast<SnesPPURegsT *>(ppu.GetRegs());
            regs->inidisp = 15;
            regs->bgmode = (Uint8)(mode | (large ? 0x30u : 0));
            regs->bg1sc = (Uint8)(0xC0u | maps);
            regs->bg2sc = (Uint8)(0xE0u | maps);
            regs->bg12nba = 0x40;
            regs->tm = regs->ts = 3;
            regs->cgwsel = 2;
            CRenderSurface surface;
            surface.Alloc(256, 8, PixelFormatGetByEnum(PIXELFORMAT_RGBA8));
            size_t position = 0;
            for (unsigned step = 0; step < 408; ++step)
            {
                /* Cross map/quadrant wrap points in both directions, change
                   fine X, and reject reuse after vertical movement. */
                unsigned distance = step < 136 ? 1u : step < 272 ? 8u : 9u;
                unsigned phase = step % 136u;
                unsigned x = (phase < 68 ? phase : 135 - phase) * distance * 8u;
                regs->bg1hofs.w = (Uint16)((x + (step & 7u)) & 1023u);
                regs->bg2hofs.w = (Uint16)((1023u - x) & 1023u);
                regs->bg1vofs.w = (Uint16)((step / 64u) * 8u);
                regs->bg2vofs.w = 3;
                regs->cgadsub = (Uint8)((step & 16u) ? 0x63 : 0);
                if ((step % 31u) == 0)
                {
                    unsigned address = (step * 23u) & 0x7FFFu;
                    *ppu.GetVramPtr(address) ^= 0x55AA;
                    render.UpdateVRAM(address);
                }
                render.BeginRender(&surface);
                for (unsigned line = 1; line <= 8; ++line)
                {
                    if (cold) render.UpdateVRAMRange(0, SNESPPU_VRAM_NUMWORDS);
                    render.RenderLine((Int32)line);
                    const uint8_t *pixels = surface.GetLinePtr((Int32)line - 1);
                    if (!cold)
                        expected.insert(expected.end(), pixels, pixels + 1024);
                    else if (memcmp(expected.data() + position, pixels, 1024))
                    {
                        fprintf(stderr, "BG scroll diverged: mode=%u large=%u maps=%u step=%u line=%u\n",
                                mode, large, maps, step, line);
                        render.EndRender();
                        return false;
                    }
                    position += 1024;
                }
                render.EndRender();
            }
        }
    }
    printf("BG scroll renderer: PASS (Mode 0/1/3/5, tile sizes, all map layouts, fine X, priorities, color math, VRAM writes)\n");
    return true;
}

/* The new pre-map cache probe must match the established warm path and
   a cold decoder, not merely one another. Reuse a world row on HDMA-like
   scroll changes; include transitions that require descriptor refetch. */
static bool CheckEarlyNormalRendering()
{
    unsigned totalHits = 0;
    unsigned modeHits[8] = {};
    unsigned mapReloads[2] = {};
    unsigned borrowHits[2] = {};
    size_t checked = 0;
    for (unsigned large : {0u, 1u})
    for (unsigned maps : {0u, 3u})
    {
        std::vector<uint8_t> expected;
        for (unsigned pass=0;pass<5;++pass)
        {
            g_RomLabEarlyBGCache = pass == 1 || pass == 3;
            g_RomLabBGBorrowPixels = pass == 2 || pass == 3;
            g_RomLabBGBorrowHits = 0;
            g_RomLabEarlyBGHits = 0;
            g_RomLabBGMapReloads = 0;
            SnesPPU ppu;
            SnesPPURender render{};
            render.SetPPU(&ppu);
            ppu.SetPPURender(&render);
            ppu.Reset();
            uint32_t seed=0x31415926;
            for(unsigned i=0;i<SNESPPU_VRAM_NUMWORDS;++i) {
                seed=seed*1664525u+1013904223u;
                *ppu.GetVramPtr(i)=(Uint16)(seed>>16);
            }
            for(unsigned i=0;i<256;++i) ppu.GetCGData()[i]=(Uint16)(i*317u&0x7fff);
            render.UpdateVRAMRange(0,SNESPPU_VRAM_NUMWORDS);
            auto *r=const_cast<SnesPPURegsT *>(ppu.GetRegs());
            r->inidisp=15;
            r->bg1sc=0xc0|maps; r->bg2sc=0xd0|maps; r->bg3sc=0xe0|maps; r->bg4sc=0xf0|maps;
            r->bg12nba=0x40; r->bg34nba=0x06;
            r->tm=7; r->ts=3; r->cgwsel=2; r->cgadsub=0x63;
            CRenderSurface surface;
            surface.Alloc(256,64,PixelFormatGetByEnum(PIXELFORMAT_RGBA8));
            size_t pos=0;
            for(unsigned frame=0;frame<96;++frame)
            {
                const Uint8 mode=frame%16==12?5:frame%16==13?1:((frame/16)%3==0?0:(frame/16)%3==1?3:1);
                const unsigned hitsBefore=g_RomLabEarlyBGHits;
                ppu.Write8(0x2105, mode | (large?0xf0:0));
                ppu.Write8(0x2106,frame%16==14?0x37:0);
                r->tm=(frame%11==0)?3:15;
                r->ts=(frame%9==0)?0:11;
                r->cgadsub=(frame%8==0)?0:0x63;
                // Some frames change unrelated VRAM, others change a map
                // row or CHR bytes. Keep the remaining repeated rows warm.
                if(frame%9==3 || frame%9==4 || frame%9==5) {
                    unsigned addr=frame%9==3?0x7ff0:frame%9==4?0x6000+(frame&31):frame&63;
                    *ppu.GetVramPtr(addr)^=(Uint16)(0x3271u+frame);
                    render.UpdateVRAM(addr);
                }
                render.BeginRender(&surface);
                for(unsigned line=1;line<=64;++line)
                {
                    // Two alternating coarse scroll windows, fine X changes,
                    // map quadrant wraps, plus a fixed world-Y band.
                    const unsigned x=(line&8)?1016:248;
                    r->bg1hofs.w=(Uint16)((x+(line&7)+((frame/24)&1)*8)&1023);
                    r->bg2hofs.w=(Uint16)((x+16+(frame&7))&1023);
                    r->bg3hofs.w=(Uint16)((line*3)&31);
                    r->bg1vofs.w=(Uint16)((line<16?511-line:504)&1023);
                    r->bg2vofs.w=7; r->bg3vofs.w=3; r->bg4vofs.w=9;
                    r->bg4hofs.w=(Uint16)((line*5+frame)&31);
                    if(line==19 && frame%13==0) {
                        unsigned addr=0x6800+(frame&31);
                        *ppu.GetVramPtr(addr)^=0x5432;
                        render.UpdateVRAM(addr);
                    }
                    if(pass==4) render.UpdateVRAMRange(0,SNESPPU_VRAM_NUMWORDS);
                    render.RenderLine(line);
                    const uint8_t *pixels=surface.GetLinePtr(line-1);
                    if(pass==0) expected.insert(expected.end(),pixels,pixels+1024);
                    else if(memcmp(expected.data()+pos,pixels,1024)) {
                        fprintf(stderr,"Early normal BG mismatch pass=%u large=%u maps=%u frame=%u line=%u\n",pass,large,maps,frame,line);
                        render.EndRender();
                        g_RomLabEarlyBGCache=TRUE;
                        g_RomLabBGBorrowPixels=TRUE;
                        return false;
                    }
                    pos+=1024;
                    if(pass) ++checked;
                }
                render.EndRender();
                if(pass==1) modeHits[mode]+=g_RomLabEarlyBGHits-hitsBefore;
            }
            if(pass<2) mapReloads[pass]+=g_RomLabBGMapReloads;
            if(pass==1) totalHits+=g_RomLabEarlyBGHits;
            if(pass==2 || pass==3) borrowHits[pass-2]+=g_RomLabBGBorrowHits;
        }
    }
    g_RomLabEarlyBGCache=TRUE;
    g_RomLabBGBorrowPixels=TRUE;
#if SNPPU_BG_CACHE && SNPPU_BG_CACHE_BORROW_PIXELS
    if(!borrowHits[0] || !borrowHits[1]) { fprintf(stderr,"BG borrow path not exercised\n"); return false; }
#endif
#if SNPPU_BG_CACHE
    if(!modeHits[0] || !modeHits[1] || !modeHits[3] || !totalHits || mapReloads[1]>=mapReloads[0]) { fprintf(stderr,"Early normal BG did not reduce map reloads\n"); return false; }
#endif
    printf("Early normal BG map bypass: PASS (%zu exact warm/cold lines, %u early hits; map reloads %u -> %u; Mode 0/1/3 hits %u/%u/%u)\n",checked,totalHits,mapReloads[0],mapReloads[1],modeHits[0],modeHits[1],modeHits[3]);
    printf("BG pixel borrow: PASS (late/early paths %u/%u hits)\n",borrowHits[0],borrowHits[1]);
    return true;
}

/* Exact A/B metadata reuse across stable scanlines, HDMA-like register
   changes, mode switches, OAM writes and the physical OBJ fetch limits. */
static bool CheckScanlineMetadata()
{
    std::vector<uint8_t> expected;
    std::vector<uint8_t> status;
    for (unsigned fast=0; fast<2; ++fast)
    {
        g_RomLabScanlineMetaCache = fast != 0;
        g_RomLabBGInfoHits = g_RomLabBGInfoDecodes = g_RomLabOBJRangeUses = 0;
        SnesPPU ppu;
        SnesPPURender render{};
        render.SetPPU(&ppu);
        ppu.SetPPURender(&render);
        ppu.Reset();
        uint32_t seed=0x65c816;
        for (unsigned i=0; i<SNESPPU_VRAM_NUMWORDS; ++i)
        {
            seed=seed*1664525u+1013904223u;
            *ppu.GetVramPtr(i)=(Uint16)(seed>>16);
        }
        for (unsigned i=0; i<256; ++i)
            ppu.GetCGData()[i]=(Uint16)((i*317u)&0x7fff);
        render.UpdateVRAMRange(0,SNESPPU_VRAM_NUMWORDS);
        auto *r=const_cast<SnesPPURegsT *>(ppu.GetRegs());
        ppu.Write8(0x2100,15);
        r->tm=31; r->ts=31; r->cgwsel=2; r->cgadsub=0x7f;
        CRenderSurface surface;
        surface.Alloc(256,64,PixelFormatGetByEnum(PIXELFORMAT_RGBA8));
        size_t pos=0, lineIndex=0;
        for (unsigned frame=0; frame<16; ++frame)
        {
            ppu.Write8(0x2105,(Uint8)((frame&7)|((frame&1)?0xf0:0)));
            ppu.Write8(0x2101,(Uint8)((frame&7)<<5));
            ppu.Write8(0x2133,(Uint8)((frame&1)?0x43:0));
            ppu.Write8(0x2107,0xc0); ppu.Write8(0x2108,0xd1);
            ppu.Write8(0x2109,0xe2); ppu.Write8(0x210a,0xf3);
            ppu.Write8(0x210b,0x40); ppu.Write8(0x210c,0x62);
            ppu.Write8(0x2106,0);
            auto *o=ppu.GetOAM();
            memset(o->ObjEx,0,sizeof(o->ObjEx));
            const unsigned xValues[]={0,1,7,248,255,256,257,480,504,505,511,128};
            for(unsigned j=0;j<SNESPPU_OBJ_NUM;++j)
            {
                unsigned x=xValues[(j+frame)%12];
                o->Objs[j].uX=(Uint8)x;
                o->Objs[j].uY=(Uint8)(j<48?((j*3)&31):120+j);
                o->Objs[j].uTile=(Uint8)(j*15+frame);
                o->Objs[j].uAttrib=(Uint8)(j*11);
                o->ObjEx[j>>2]|=(Uint8)(((x>>8)|((j&1)<<1))<<((j&3)*2));
            }
            render.UpdateOAM();
            ppu.BeginFrame();
            render.BeginRender(&surface);
            for (unsigned l=1; l<=64; ++l)
            {
                // Each mutation remains constant for four lines. Cover all
                // eight configuration bytes and all eight scroll words.
                if ((l&3)==1)
                {
                    unsigned part=(l-1)/4;
                    if(part<8)
                    {
                        unsigned addr=0x2105+part;
                        Uint8 value=(Uint8)(frame*17+l*13);
                        if(part==0) value=(Uint8)((frame&7)|((frame&2)?0x30:0));
                        ppu.Write8(addr,value);
                    }
                    else
                    {
                        ppu.Write8(0x210d+(part-8),(Uint8)(l*11+frame));
                        ppu.Write8(0x210d+(part-8),(Uint8)(l*7));
                    }
                }
                if(l==33)
                {
                    // Re-evaluation invalidates the OBJ geometry mid-frame.
                    o->Objs[0].uX^=0xff;
                    o->ObjEx[0]^=3;
                    render.UpdateOAM();
                }
                if(l==49) ppu.Write8(0x2105,(Uint8)((frame+1)&7));
                render.RenderLine(l);
                const uint8_t *pixels=surface.GetLinePtr(l-1);
                if(!fast)
                {
                    expected.insert(expected.end(),pixels,pixels+1024);
                    status.push_back(r->stat77);
                }
                else if(memcmp(expected.data()+pos,pixels,1024) ||
                        status[lineIndex]!=r->stat77)
                {
                    fprintf(stderr,"scanline metadata divergence frame=%u line=%u\n",frame,l);
                    render.EndRender();
                    g_RomLabScanlineMetaCache=TRUE;
                    return false;
                }
                pos+=1024; ++lineIndex;
            }
            render.EndRender();
            ppu.EndFrame();
            ppu.AdvanceField();
        }
        if(fast && (!g_RomLabBGInfoHits || !g_RomLabBGInfoDecodes || !g_RomLabOBJRangeUses))
            return false;
        if(!fast && (g_RomLabBGInfoHits || g_RomLabOBJRangeUses))
            return false;
    }
    g_RomLabScanlineMetaCache=TRUE;
    printf("Scanline metadata: PASS (1024 lines, all modes, scroll/config changes, OBJ range/time-over; %u BG hits, %u decodes, %u OBJ ranges)\n",
           g_RomLabBGInfoHits,g_RomLabBGInfoDecodes,g_RomLabOBJRangeUses);
    return true;
}

/* Exact mapped-source versus trapped-source DMA: the latter always takes
   the old staging-buffer route. Test page/bank wraps, odd tails and
   split budgets; compare every intermediate channel/PPU/CPU state. */
static Uint8 ReadDMATestSource(SNCpuT *cpu, Uint32 addr)
{
    return ((const Uint8 *)cpu->pUserData)[(Uint16)addr];
}
static bool CheckMappedVRAMDMA()
{
    unsigned cases=0;
    std::vector<Uint8> source(65536);
    for (unsigned i=0;i<source.size();++i) source[i]=(Uint8)(i*73u+(i>>8)*19u+7);
    for (unsigned from : {0x0100u,0x0101u,0x1ffdu,0x1fffu,0xfffdu,0xffffu})
    for (unsigned count : {1u,2u,3u,31u,64u,257u,518u})
    for (unsigned vmain : {0u,0x80u,0x84u,0x81u})
    for (unsigned budget : {48u,1364u,8192u})
    {
        SNCpuT cpus[2]; SnesPPU ppus[2]; SnesDMAC dmas[2];
        auto renders=std::make_unique<SnesPPURender[]>(2);
        for (unsigned side=0;side<2;++side)
        {
            SNCPUNew(&cpus[side]); cpus[side].pUserData=source.data();
            if (!side) SNCPUSetBank(&cpus[side],0x7e0000,0x10000,source.data(),TRUE);
            else SNCPUSetTrap(&cpus[side],0x7e0000,0x10000,ReadDMATestSource,NULL);
            cpus[side].uOpenBus=0x99;
            renders[side].SetPPU(&ppus[side]);
            ppus[side].SetPPURender(&renders[side]);
            ppus[side].Reset();
            ppus[side].Write8(0x2100,0x80);
            ppus[side].Write8(0x2115,(Uint8)vmain);
            ppus[side].Write8(0x2116,0xfa);
            ppus[side].Write8(0x2117,0x7f);
            dmas[side].SetCPU(&cpus[side]); dmas[side].SetPPU(&ppus[side]);
            dmas[side].SetVideoLine(0);
            dmas[side].Write8(0,0,1); dmas[side].Write8(0,1,0x18);
            dmas[side].Write8(0,2,(Uint8)from); dmas[side].Write8(0,3,(Uint8)(from>>8));
            dmas[side].Write8(0,4,0x7e);
            dmas[side].Write8(0,5,(Uint8)count); dmas[side].Write8(0,6,(Uint8)(count>>8));
            dmas[side].SetMDMAEnable(1);
        }
        unsigned slices=0;
        do
        {
            for (unsigned side=0;side<2;++side)
            {
                SNCPUAddCycles(&cpus[side],budget);
                dmas[side].ProcessMDMA();
            }
            bool same=cpus[0].Cycles==cpus[1].Cycles &&
                cpus[0].uOpenBus==cpus[1].uOpenBus &&
                dmas[0].GetMDMAEnable()==dmas[1].GetMDMAEnable() &&
                !memcmp(ppus[0].GetRegs(),ppus[1].GetRegs(),sizeof(SnesPPURegsT)) &&
                !memcmp(ppus[0].GetVramPtr(0),ppus[1].GetVramPtr(0),65536);
            for (unsigned reg=0;reg<7;++reg)
                same= same && dmas[0].Read8(0,reg)==dmas[1].Read8(0,reg);
            if (!same || ++slices>1024)
            {
                fprintf(stderr,"Mapped VRAM DMA mismatch src=%04x count=%u vmain=%02x budget=%u slice=%u\n",from,count,vmain,budget,slices);
                return false;
            }
        } while(dmas[0].GetMDMAEnable());
        ++cases;
    }
    printf("Mapped VRAM DMA: PASS (%u mapped/trapped cases)\n",cases);
    return true;
}

/* Compare the generalized mapped memory-port path to the independent
   per-byte bus path (trapped but otherwise inert source). Includes all
   address modes, odd lengths, wraps and split MDMA budgets. */
static bool CheckMappedMemoryDMA()
{
    struct Dst { unsigned mode, port; };
    const Dst dest[]={{0,4},{2,4},{6,4},{0,0x22},{2,0x22},{6,0x22},
                      {0,0x18},{2,0x19},{6,0x18},{5,0x18}};
    std::vector<Uint8> source(65536);
    for(unsigned i=0;i<source.size();++i) source[i]=(Uint8)(i*73u+(i>>8)*19u+7);
    unsigned cases=0;
    for(auto d:dest)
    for(unsigned step:{0u,8u,16u,24u})
    for(unsigned from:{0x100u,0x1fffu,0x2000u,0xffffu})
    for(unsigned count:{1u,3u,63u,257u})
    for(unsigned budget:{48u,1364u})
    {
        SNCpuT cpu[2]; SnesPPU ppu[2]; SnesDMAC dma[2];
        auto render=std::make_unique<SnesPPURender[]>(2);
        for(unsigned j=0;j<2;++j) {
            SNCPUNew(&cpu[j]);cpu[j].pUserData=source.data();
            if(j) SNCPUSetTrap(&cpu[j],0x7e0000,0x10000,ReadDMATestSource,NULL);
            else SNCPUSetBank(&cpu[j],0x7e0000,0x10000,source.data(),TRUE);
            render[j].SetPPU(&ppu[j]);ppu[j].SetPPURender(&render[j]);ppu[j].Reset();
            ppu[j].Write8(0x2100,0x80);ppu[j].Write8(0x2115,0x80);
            ppu[j].Write8(0x2116,0xfe);ppu[j].Write8(0x2117,0x7f);
            ppu[j].Write8(0x2121,0xff);ppu[j].WriteCGDATA(0x8a);
            ppu[j].Write8(0x2102,0xff);ppu[j].Write8(0x2103,0);
            dma[j].SetCPU(&cpu[j]);dma[j].SetPPU(&ppu[j]);dma[j].SetVideoLine(225);
            unsigned regs[]={d.mode|step,d.port,from&255u,from>>8,0x7e,count&255u,count>>8};
            for(unsigned k=0;k<7;++k)dma[j].Write8(0,k,(Uint8)regs[k]);
            dma[j].SetMDMAEnable(1);
        }
        unsigned slices=0;
        do {
            for(unsigned j=0;j<2;++j){
                SNCPUAddCycles(&cpu[j],budget);dma[j].ProcessMDMA();
            }
            bool same=cpu[0].Cycles==cpu[1].Cycles &&
                cpu[0].uOpenBus==cpu[1].uOpenBus &&
                dma[0].GetMDMAEnable()==dma[1].GetMDMAEnable() &&
                !memcmp(ppu[0].GetRegs(),ppu[1].GetRegs(),sizeof(SnesPPURegsT)) &&
                !memcmp(ppu[0].GetOAM(),ppu[1].GetOAM(),sizeof(SnesOAMT)) &&
                !memcmp(ppu[0].GetCGData(),ppu[1].GetCGData(),512) &&
                !memcmp(ppu[0].GetVramPtr(0),ppu[1].GetVramPtr(0),65536);
            for(unsigned k=0;k<7;++k)same=same&&dma[0].Read8(0,k)==dma[1].Read8(0,k);
            if(!same || ++slices>1024) {
                fprintf(stderr,"Memory DMA mismatch mode=%u port=%02x step=%u src=%04x len=%u budget=%u slice=%u\n",
                        d.mode,d.port,step,from,count,budget,slices);return false;
            }
        }while(dma[0].GetMDMAEnable());
        ++cases;
    }
    printf("Mapped OAM/CGRAM/VRAM DMA: PASS (%u differential cases)\n",cases);
    return true;
}

struct DMABusEvent { Uint32 address; Int32 clock; Uint8 data; bool write; };
struct DMABusFixture
{
    std::vector<DMABusEvent> events;
    Uint8 lastWritten=0x30;
};
static Uint8 DMABusRead(SNCpuT *cpu, Uint32 addr)
{
    auto &f=*static_cast<DMABusFixture *>(cpu->pUserData);
    const Uint8 value=(Uint8)(f.lastWritten+3u+(addr&7u));
    f.events.push_back({addr,SNCPUGetCounter(cpu,SNCPU_COUNTER_LINE),value,false});
    return value;
}
static void DMABusWrite(SNCpuT *cpu, Uint32 addr, Uint8 data)
{
    auto &f=*static_cast<DMABusFixture *>(cpu->pUserData);
    f.events.push_back({addr,SNCPUGetCounter(cpu,SNCPU_COUNTER_LINE),data,true});
    f.lastWritten=data;
}

/* The source explicitly depends on the preceding B-bus callback. An
   implementation that reads a whole burst first cannot satisfy this
   oracle, even if its final destination byte count happens to match. */
static bool CheckMDMABusOrdering()
{
    static const Uint8 pattern[8][4]={
        {0,0,0,0},{0,1,0,1},{0,0,0,0},{0,0,1,1},
        {0,1,2,3},{0,1,0,1},{0,0,0,0},{0,0,1,1}};
    unsigned cases=0;
    for(unsigned mode=0;mode<8;++mode)
    for(unsigned step=0;step<4;++step)
    for(unsigned from:{0x0010u,0xfffeu})
    for(unsigned count:{3u,9u,33u}) {
        SNCpuT cpu;SNCPUNew(&cpu);
        DMABusFixture f;cpu.pUserData=&f;
        SNCPUSetTrap(&cpu,0x7e0000,0x10000,DMABusRead,NULL);
        SNCPUSetTrap(&cpu,0x002000,0x2000,NULL,DMABusWrite);
        SnesPPU ppu;SnesPPURender r;r.SetPPU(&ppu);ppu.SetPPURender(&r);ppu.Reset();
        SnesDMAC dma;dma.SetCPU(&cpu);dma.SetPPU(&ppu);dma.SetVideoLine(225);
        unsigned regs[]={mode|(step<<3),0x40u,from&255u,from>>8,0x7eu,count,0};
        for(unsigned k=0;k<7;++k)dma.Write8(0,k,(Uint8)regs[k]);
        SNCPUAddCycles(&cpu,4096);dma.SetMDMAEnable(1);dma.ProcessMDMA();
        Uint8 last=0x30;
        const int delta=step==0?1:step==2?-1:0;
        bool ok=f.events.size()==count*2u && !dma.GetMDMAEnable();
        for(unsigned i=0;ok&&i<count;++i) {
            Uint32 a=0x7e0000u|(Uint16)(from+delta*(int)i);
            Uint8 expected=(Uint8)(last+3+(a&7));
            auto &rd=f.events[i*2];auto &wr=f.events[i*2+1];
            ok=!rd.write && wr.write && rd.address==a &&
                wr.address==(0x2140u|pattern[mode][i&3]) &&
                rd.clock==(Int32)(24+8*i) && wr.clock==rd.clock &&
                rd.data==expected && wr.data==expected;
            last=expected;
        }
        if(!ok || cpu.uOpenBus!=last) {
            fprintf(stderr,"MDMA ordered bus mismatch mode=%u step=%u src=%04x count=%u events=%zu\n",
                mode,step,from,count,f.events.size());return false;
        }
        ++cases;
    }
    printf("MDMA per-byte A/B trap ordering and clocks: PASS (%u cases)\n",cases);
    return true;
}

static bool CheckMDMAPPUTimedSource()
{
    unsigned cases=0;
    // Trapped increment/decrement sources must observe advancing DMA time
    // even when the destination is a normally bulk-capable PPU port.
    for(unsigned step : {0u,16u})
    for(unsigned port : {4u,0x18u,0x22u})
    for(unsigned from : {0x8000u,0xffffu})
    {
        SNCpuT cpu;SNCPUNew(&cpu);
        DMABusFixture f;cpu.pUserData=&f;
        SNCPUSetTrap(&cpu,0x7e0000,0x10000,DMABusRead,NULL);
        SnesPPU ppu;SnesPPURender r;r.SetPPU(&ppu);ppu.SetPPURender(&r);ppu.Reset();
        ppu.Write8(0x2100,0x80);
        SnesDMAC dma;dma.SetCPU(&cpu);dma.SetPPU(&ppu);dma.SetVideoLine(225);
        unsigned regs[]={step,port,from&255u,from>>8,0x7eu,17u,0};
        for(unsigned k=0;k<7;++k)dma.Write8(0,k,(Uint8)regs[k]);
        SNCPUAddCycles(&cpu,4096);dma.SetMDMAEnable(1);dma.ProcessMDMA();
        bool ok=f.events.size()==17 && !dma.GetMDMAEnable();
        for(unsigned k=0;ok&&k<17;++k)
            ok=!f.events[k].write && f.events[k].clock==(Int32)(24+8*k) &&
               f.events[k].address==(0x7e0000u|(Uint16)(from+(step?-1:1)*(int)k));
        if(!ok) {fprintf(stderr,"MDMA trapped PPU source timing failed\n");return false;}
        ++cases;
    }
    // A zero DAS register is 65,536 bytes, not an empty command.
    // Completed fixed-source palette DMA must wrap DAS, keep the source
    // address, and commit the same color to every palette entry.
    {
        SNCpuT cpu;SNCPUNew(&cpu);
        std::vector<Uint8> source(65536,0x35);
        SNCPUSetBank(&cpu,0x7e0000,0x10000,source.data(),TRUE);
        SnesPPU ppu;SnesPPURender r;r.SetPPU(&ppu);ppu.SetPPURender(&r);ppu.Reset();
        ppu.Write8(0x2100,0x80);
        SnesDMAC dma;dma.SetCPU(&cpu);dma.SetPPU(&ppu);dma.SetVideoLine(225);
        unsigned regs[]={8u,0x22u,0xffu,0xffu,0x7eu,0u,0u};
        for(unsigned k=0;k<7;++k)dma.Write8(0,k,(Uint8)regs[k]);
        const Int32 clocks=65536*8+32; // start, global, channel, resume
        SNCPUAddCycles(&cpu,clocks);dma.SetMDMAEnable(1);dma.ProcessMDMA();
        if(dma.GetMDMAEnable() || dma.Read8(0,2)!=0xff || dma.Read8(0,3)!=0xff ||
           dma.Read8(0,5) || dma.Read8(0,6) || cpu.Cycles!=0 || cpu.uOpenBus!=0x35)
            return false;
        for(unsigned k=0;k<256;++k)if(ppu.GetCGData()[k]!=0x3535)return false;
        ++cases;
    }
    printf("MDMA timed PPU source and 64 KiB count: PASS (%u cases)\n",cases);
    return true;
}

/* Exercise actual Mode 2 decoding on repeated screen lines, with OPT
   register transitions and mutations in BG3, tilemap and character RAM. */
static bool CheckOptMapPolicy()
{
    SnesPPUOptMapPolicy policy{};
    for (unsigned shift=0; shift<4; ++shift)
    {
        for (unsigned n=0;n<1024;++n)
        {
            if (!policy.Probe()) return false;
            policy.Record(FALSE);
        }
        const unsigned count = 256u << std::min(shift,2u);
        for (unsigned n=0;n<count;++n)
            if (policy.Probe()) return false;
    }
    // One successful probe window brings the policy back to initial
    // backoff. Warm map reuse must keep admission open.
    for (unsigned n=0;n<2048;++n)
    {
        if (!policy.Probe()) return false;
        policy.Record(n%1024==0);
    }
    if (policy.backoff || policy.skip) return false;
    for (unsigned n=0;n<1024;++n)
    {
        if (!policy.Probe()) return false;
        policy.Record(FALSE);
    }
    if (policy.skip!=256) return false;
    puts("Mode 2 map admission: PASS (zero-hit backoff, bounded retry, warm recovery)");
    return true;
}

static bool CheckOptLineRendering()
{
    size_t checked = 0;
    uint64_t times[2]={};
    g_RomLabOptHits = g_RomLabOptStores = g_RomLabNormalMode2Hits = g_RomLabOptMapHits = g_RomLabOptMapBypass = 0;
    for (unsigned maps : {0u, 3u})
    {
        std::vector<uint8_t> expected;
        for (unsigned cold=0; cold<3; ++cold)
        {
            SnesPPU ppu;
            SnesPPURender render{};
            render.SetPPU(&ppu);
            ppu.SetPPURender(&render);
            ppu.Reset();
            uint32_t seed=0x829c16a5u;
            for(unsigned i=0;i<SNESPPU_VRAM_NUMWORDS;++i)
            {
                seed=seed*1664525u+1013904223u;
                *ppu.GetVramPtr(i)=(Uint16)(seed>>16);
            }
            for(unsigned i=0;i<256;++i) ppu.GetCGData()[i]=(Uint16)(i*127u & 0x7fffu);
            render.UpdateVRAMRange(0,SNESPPU_VRAM_NUMWORDS);
            auto *r=const_cast<SnesPPURegsT *>(ppu.GetRegs());
            r->inidisp=15; r->bgmode=2; r->bg1sc=0xc0|maps;
            r->bg2sc=0xd0|maps; r->bg3sc=0xe0|maps;
            r->bg12nba=0x40; r->tm=r->ts=3; r->cgwsel=2; r->cgadsub=0x63;
            CRenderSurface surface;
            surface.Alloc(256,224,PixelFormatGetByEnum(PIXELFORMAT_RGBA8));
            size_t pos=0;
            g_RomLabOptCache = cold != 2;
            const auto begin=std::chrono::steady_clock::now();
            for(unsigned f=0;f<96;++f)
            {
                r->bg1hofs.w=(Uint16)((f/8)*5);
                r->bg2hofs.w=(Uint16)(1023-(f/8)*11);
                r->bg1vofs.w=(Uint16)(7+f/4); r->bg2vofs.w=(Uint16)(511-f/4);
                r->bg3hofs.w=(Uint16)((f/16)*8);
                r->bg3vofs.w=(Uint16)((f/24)*8);
                Uint8 bgmode=(f%24==16)?0x42:2; // offset source tile size
                if(f%24==18) bgmode=0x12; // 16x16 target: fallback
                if(f%24==19) bgmode=0x22;
                if(f%24==21) bgmode=1;
                if(f%24==22) bgmode=5;
                ppu.Write8(0x2105,bgmode);
                r->tm = (f%12==9)?1:3;
                r->ts = (f%12==10)?2:3;
                r->cgwsel = (f%12==11)?0x12:2;
                if(f%8==3) { ppu.GetCGData()[f&255] ^= 0x7fff; render.UpdateCGRAM(f&255,ppu.GetCGData()[f&255]); }
                r->setini = (f%24==20)?SNESPPU_SETINI_INTERLACE:0;
                r->mosaic=(f%24==17)?0x31:0;
                if (!(f % 16))
                {
                    // Alternate which BG is offset-enabled, including neither
                    // and both. Cover the full wrapped BG3 map.
                    const unsigned enable = ((f/16)%4)*0x2000;
                    for (unsigned i=0;i<(maps?4096u:1024u);++i)
                    {
                        auto *word=ppu.GetVramPtr(0x6000+i);
                        *word=(*word&~0x6000u)|enable;
                    }
                    render.UpdateVRAMRange(0x6000,maps?4096u:1024u);
                }
                if(f%8==2 || f%8==4 || f%8==6)
                {
                    unsigned base=f%8==2?0x7000:f%8==4?0x6000:0;
                    unsigned address=(base+((f*17)&1023))&0x7fff;
                    *ppu.GetVramPtr(address)^=0xffff;
                    render.UpdateVRAM(address);
                }
                // Blank CHR rows exercise the no-pixel-copy path while
                // another layer still renders. Restore nonzero CHR later.
                if(f==80 || f==88) {
                    uint32_t resetSeed=0x829c16a5u;
                    for(unsigned i=0;i<0x4000;++i) {
                        resetSeed=resetSeed*1664525u+1013904223u;
                        *ppu.GetVramPtr(i)=f==80?0:(Uint16)(resetSeed>>16);
                    }
                    render.UpdateVRAMRange(0,0x4000);
                }
                render.BeginRender(&surface);
                for(unsigned line=1;line<=224;++line)
                {
                    if(cold == 1) render.UpdateVRAMRange(0,SNESPPU_VRAM_NUMWORDS);
                    render.RenderLine(line);
                    const uint8_t *pixels=surface.GetLinePtr(line-1);
                    if(!cold) expected.insert(expected.end(),pixels,pixels+1024);
                    else if(memcmp(expected.data()+pos,pixels,1024))
                    {
                        fprintf(stderr,"OPT cache mismatch map=%u frame=%u line=%u\n",maps,f,line);
                        render.EndRender(); return false;
                    }
                    pos+=1024;
                }
                render.EndRender();
            }
            if(cold) checked+=pos/1024;
            if(cold != 1)
                times[cold==2] += std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now()-begin).count();
        }
    }
    g_RomLabOptCache = TRUE;
    printf("Mode 2 OPT cache: PASS (%zu warm/cold/disabled raster lines; host %.3f/%.3f ms enabled/disabled)\n",
        checked, times[0]/1e6, times[1]/1e6);
    printf("Mode 2 cache host probes: %u OPT hits, %u normal hits, %u stores\n",g_RomLabOptHits-g_RomLabNormalMode2Hits,g_RomLabNormalMode2Hits,g_RomLabOptStores);
#if SNPPU_BG_CACHE && SNPPU_BG_CACHE_OPT
    printf("Mode 2 OPT map reuse: %u hits, %u adaptive bypasses\n",g_RomLabOptMapHits,g_RomLabOptMapBypass);
    if (!g_RomLabOptMapHits || !g_RomLabOptMapBypass || g_RomLabNormalMode2Hits == g_RomLabOptHits) return false;
    if (SNPPU_BG_CACHE_MODE2_NORMAL && !g_RomLabNormalMode2Hits) return false;
#endif
    return true;
}

/* Sources selected by CGADSUB can be entirely absent after composition.
   Compare their output with math disabled across clipping/brightness/hires.
   BG2 remains enabled on TS, making a dropped visible hires screen detectable. */
static bool CheckEmptyMathRendering()
{
    unsigned cases = 0;
    for (unsigned mode : {1u, 5u, 6u, 7u})
    for (unsigned pseudo : {0u, 8u})
    for (unsigned cgw : {2u, 0x32u, 0xC2u, 0xE2u})
    for (unsigned brightness : {0u, 7u, 15u})
    {
        std::vector<uint8_t> expected;
        for (unsigned math : {0u, 0x12u})
        {
            std::unique_ptr<SnesPPU> ppuStorage(new SnesPPU);
            std::unique_ptr<SnesPPURender> renderStorage(new SnesPPURender{});
            SnesPPU &ppu = *ppuStorage;
            SnesPPURender &render = *renderStorage;
            render.SetPPU(&ppu);
            ppu.SetPPURender(&render);
            ppu.Reset();
            uint32_t seed = 0x2131;
            for (unsigned i = 0; i < SNESPPU_VRAM_NUMWORDS; ++i)
            {
                seed = seed * 1664525u + 1013904223u;
                *ppu.GetVramPtr(i) = (Uint16)(seed >> 16);
            }
            for (unsigned i = 0; i < 256; ++i)
                ppu.GetCGData()[i] = (Uint16)((i * 317u) & 0x7FFFu);
            render.UpdateVRAMRange(0, SNESPPU_VRAM_NUMWORDS);
            SnesPPURegsT *regs = const_cast<SnesPPURegsT *>(ppu.GetRegs());
            regs->inidisp = (Uint8)brightness;
            regs->bgmode = (Uint8)mode;
            regs->setini = (Uint8)pseudo;
            regs->bg1sc = 0xC0;
            regs->bg2sc = 0xE0;
            regs->bg12nba = 0x40;
            regs->tm = 1;
            regs->ts = 2;
            regs->cgwsel = (Uint8)cgw;
            /* The portable blender's legacy simple pseudo-hires path expects
               a GS backend. Keep both reference scenes on its general path. */
            regs->cgadsub = (Uint8)((!math && pseudo && mode != 5 && mode != 6) ? 8u : math);
            regs->m7a.w = 277; regs->m7c.w = (Uint16)-141;
            regs->m7b.w = 91; regs->m7d.w = 240;
            CRenderSurface surface;
            surface.Alloc(256, 8, PixelFormatGetByEnum(PIXELFORMAT_RGBA8));
            render.BeginRender(&surface);
            for (unsigned line = 1; line <= 8; ++line)
            {
                render.RenderLine((Int32)line);
                const uint8_t *pixels = surface.GetLinePtr((Int32)line - 1);
                if (!math) expected.insert(expected.end(), pixels, pixels + 1024);
                else if (memcmp(expected.data() + (line - 1) * 1024, pixels, 1024))
                {
                    fprintf(stderr, "Empty math diverged: mode=%u pseudo=%u cgw=%02X bright=%u line=%u\n",
                            mode, pseudo, cgw, brightness, line);
                    render.EndRender();
                    return false;
                }
            }
            render.EndRender();
        }
        cases++;
    }
    printf("Empty math renderer: PASS (%u scenes; clipping, brightness, TS, native/pseudo hires)\n", cases);
    return true;
}

struct WordTrapProbe {
    struct Event { Uint32 address, clock, machine, bus, value; };
    Event events[2];
    Uint32 count;
    Bool remap, abort;
    Uint8 ram[SNCPU_BANK_SIZE];
};

static void WordTrapRecord(SNCpuT *cpu, Uint32 addr, Uint32 value)
{
    WordTrapProbe *probe = (WordTrapProbe *)cpu->pUserData;
    if (probe->count < 2)
        probe->events[probe->count] = {addr, (Uint32)SNCPUGetCounter(cpu, SNCPU_COUNTER_LINE),
                                      cpu->uCpuCycleCount, cpu->uOpenBus, value};
    if (probe->count++ == 0)
    {
        if (probe->remap)
        {
            Uint32 base = addr & ~SNCPU_BANK_MASK;
            SNCPUSetBank(cpu, base, SNCPU_BANK_SIZE, probe->ram, TRUE);
            SNCPUSetMemSpeed(cpu, base, SNCPU_BANK_SIZE, SNCPU_CYCLE_SLOW);
        }
        if (probe->abort) SNCPUAbort(cpu);
    }
}

static Uint8 SNCPU_TRAPFUNC WordTrapRead(SNCpuT *cpu, Uint32 addr)
{
    Uint8 value = (addr & 1) ? 0xA5 : 0x34;
    WordTrapRecord(cpu, addr, value);
    return value;
}

static void SNCPU_TRAPFUNC WordTrapWrite(SNCpuT *cpu, Uint32 addr, Uint8 value)
{
    WordTrapRecord(cpu, addr, value);
}

static bool CheckPlainWordDifferential()
{
    // Execute real 16-bit LDA/STA instructions with and without the shared
    // trap helper. Cover a map/speed change and an abort after the low byte.
    for (unsigned fixture = 0; fixture < 16; ++fixture)
    {
        const Bool write = fixture & 1, remap = !!(fixture & 2),
                   abort = !!(fixture & 4), edge = !!(fixture & 8);
        const Uint16 addr = edge ? 0x3FFF : 0x3000;
        WordTrapProbe probe[2] = {};
        SNCpuRegsT regs[2] = {};
        Uint32 machine[2], clock[2];
        Uint8 bus[2];
        Int32 cycles[2];
        for (unsigned fast = 0; fast < 2; ++fast)
        {
            std::unique_ptr<SNCpuT> cpu(new SNCpuT);
            SNCPUNew(cpu.get());
            Uint8 program[SNCPU_BANK_SIZE] = {};
            program[0] = write ? 0x8D : 0xAD;
            program[1] = (Uint8)addr; program[2] = (Uint8)(addr >> 8);
            program[3] = 0xDB;
            SNCPUSetBank(cpu.get(), 0x808000, SNCPU_BANK_SIZE, program, FALSE);
            SNCPUSetTrap(cpu.get(), 0x2000, 2 * SNCPU_BANK_SIZE, WordTrapRead, WordTrapWrite);
            SNCPUSetMemSpeed(cpu.get(), 0x2000, 2 * SNCPU_BANK_SIZE, SNCPU_CYCLE_FAST);
            cpu->pUserData = &probe[fast];
            probe[fast].remap = remap; probe[fast].abort = abort;
            memset(probe[fast].ram, 0xA5, sizeof(probe[fast].ram));
            cpu->Regs.rPC = 0x808000; cpu->Regs.rE = 0; cpu->Regs.rP = SNCPU_FLAG_I;
            cpu->Regs.rA.w = 0xA534;
            cpu->Regs.rS.w = 0x1FFF;
            SNCPUAddCycles(cpu.get(), 1000);
            g_RomLabPlainWords = (Bool)fast;
            g_RomLabPlainWordReads = g_RomLabPlainWordWrites = 0;
            if (abort) SNCPUExecute(cpu.get()); else SNCPUExecuteOne(cpu.get());
            const Uint64 used = g_RomLabPlainWordReads + g_RomLabPlainWordWrites;
            if (used != (fast && !edge ? 1u : 0u) ||
                probe[fast].count != (remap && !edge ? 1u : 2u) ||
                cpu->Regs.rPC != 0x808003 || cpu->uCpuCycleCount != 5 ||
                SNCPUGetCounter(cpu.get(), SNCPU_COUNTER_LINE) !=
                    (3 * SNCPU_CYCLE_SLOW + SNCPU_CYCLE_FAST +
                    (remap && !edge ? SNCPU_CYCLE_SLOW : SNCPU_CYCLE_FAST)))
            {
                fprintf(stderr, "word trap fixture %u/%u count=%u used=%llu clock=%d pc=%x\n",
                        fixture, fast, probe[fast].count, (unsigned long long)used,
                        SNCPUGetCounter(cpu.get(), SNCPU_COUNTER_LINE), cpu->Regs.rPC);
                return false;
            }
            regs[fast] = cpu->Regs; machine[fast] = cpu->uCpuCycleCount;
            clock[fast] = SNCPUGetCounter(cpu.get(), SNCPU_COUNTER_LINE);
            cycles[fast] = cpu->Cycles; bus[fast] = cpu->uOpenBus;
        }
        if (memcmp(&probe[0], &probe[1], sizeof(probe[0])) ||
            memcmp(&regs[0], &regs[1], sizeof(regs[0])) ||
            machine[0] != machine[1] || clock[0] != clock[1] ||
            cycles[0] != cycles[1] || bus[0] != bus[1])
        {
            fprintf(stderr, "word trap differential mismatch (%u)\n", fixture);
            return false;
        }
    }
    g_RomLabPlainWords = TRUE;
    puts("16-bit ordinary CPU trap differential: PASS (16 fixtures)");
    return true;
}

static bool CheckWRAMPollDifferential()
{
    // Taken/non-taken, E/M modes, branch entry, program and data page
    // boundaries, MMIO exclusion and an NMI that changes the polled flag.
    for (unsigned fixture = 0; fixture < 11; ++fixture)
    {
        std::unique_ptr<SnesStateT> states[2];
        Uint32 machine[2]; Uint8 openBus[2];
        const Bool wide = fixture == 2 || fixture == 5;
        const Bool beq = fixture == 1 || fixture == 2 || fixture == 5 || fixture == 7;
        const Uint16 addr = fixture == 5 ? 0x1FFF : fixture == 7 ? 0x4212 : 0x00B8;
        const Uint32 program = fixture == 4 ? 0x1FFD : fixture == 9 ? 0x00FD : 0;
        const Bool shouldSkip = fixture == 0 || fixture == 1 || fixture == 2 ||
                                fixture == 3 || fixture == 8 || fixture == 9 || fixture == 10;
        for (int fast = 0; fast < 2; ++fast)
        {
            auto image = BuildSelfTestRom();
            const Uint8 code[] = {0x2C, (Uint8)addr, (Uint8)(addr >> 8),
                                  (Uint8)(beq ? 0xF0 : 0xD0), 0xFB, 0x80, 0xFE};
            memcpy(image.data()+program, code, sizeof(code));
            const Uint8 nmi[] = {0x9C, 0xB8, 0x00, 0x40}; // STZ flag; RTI
            memcpy(image.data()+0x200, nmi, sizeof(nmi));
            image[0x7FEA] = 0; image[0x7FEB] = 0x82;
            image[0x7FFA] = 0; image[0x7FFB] = 0x82;
            if (fixture == 10) ((SNRomInfoT *)&image[0x7FC0])->RomMakeup = 0x30;
            CMemFileIO file; file.Open(image.data(), (Uint32)image.size());
            SnesRom rom;
            if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE) return false;
            SnesSystem system; system.SetSnesRom(&rom); system.Reset();
            SNCpuT *cpu = system.GetCpu();
            cpu->Regs.rPC = 0x808000 + program + (fixture == 3 ? 3 : 0);
            cpu->Regs.rE = fixture == 0 || fixture == 9;
            cpu->Regs.rP = SNCPU_FLAG_X | SNCPU_FLAG_I | (wide ? 0 : SNCPU_FLAG_M);
            cpu->Regs.rA.w = wide ? 0x8000 : 1;
            cpu->Regs.rDB = fixture == 2 ? 0x7E0000 : 0;
            cpu->Regs.rDP = 0; cpu->Regs.rS.w = 0x01FF; cpu->uSignal = 0;
            if (fixture != 7)
                SNCPUWrite8(cpu, 0x7E0000 + addr, beq || fixture == 6 ? 0 : 1);
            if (fixture == 8)
                SNCPUWrite8(cpu, 0x004200, 0x80);
            if (fixture == 10)
                SNCPUWrite8(cpu, 0x00420D, 1);
            Emu::SysInputT input = {};
            for (size_t i = 1; i < EMUSYS_DEVICE_NUM; ++i)
                input.uPad[i] = EMUSYS_DEVICE_DISCONNECTED;
            g_RomLabWRAMPollFastPath = (Bool)fast; g_RomLabWRAMPollSkipped = 0;
            for (int f = 0; f < 3; ++f)
                system.ExecuteFrame(&input, NULL, NULL, Emu::System::MODE_ACCURATEDETERMINISTIC);
            if (fixture == 8 && SNCPUPeek8(cpu, 0x7E00B8) != 0) return false;
            if (fast && (g_RomLabWRAMPollSkipped != 0) != (shouldSkip != 0))
            {
                fprintf(stderr, "WRAM poll unexpected skip count (%u): %llu\n", fixture,
                        (unsigned long long)g_RomLabWRAMPollSkipped);
                return false;
            }
            if (fast) printf("WRAM polling fixture %u: %llu iterations skipped\n", fixture,
                            (unsigned long long)g_RomLabWRAMPollSkipped);
            states[fast].reset(new SnesStateT); system.SaveState(states[fast].get());
            machine[fast] = cpu->uCpuCycleCount; openBus[fast] = cpu->uOpenBus;
        }
        if (memcmp(states[0].get(), states[1].get(), sizeof(SnesStateT)) ||
            machine[0] != machine[1] || openBus[0] != openBus[1])
        {
            fprintf(stderr, "WRAM poll differential mismatch (%u): machine %u/%u, bus %02x/%02x\n",
                    fixture, machine[0], machine[1], openBus[0], openBus[1]);
            return false;
        }
    }
    g_RomLabWRAMPollFastPath = TRUE;
    puts("WRAM polling differential: PASS"); return true;
}

static bool CheckLoadPollDifferential()
{
    // Live instruction decoding, 8/16-bit LDA, all four predicates,
    // phase entry, FastROM, mapping boundaries, NMI and VBlank transitions.
    struct Fixture {
        const char *name;
        Uint8 load, branch;
        Uint16 addr, value;
        bool wide, emulation, compare, branchEntry, pageCross, codeCross, nmi, fastRom, skip;
        Uint8 joyEnable;
    };
    const Fixture fixtures[] = {
        {"abs BEQ",       0xad,0xf0,0x00b8,0x0000,0,0,0,0,0,0,0,0,1,0},
        {"abs BNE",       0xad,0xd0,0x00b8,0x0021,0,0,0,0,0,0,0,0,1,0},
        {"DP BEQ",        0xa5,0xf0,0x00b8,0x0000,0,1,0,0,0,0,0,0,1,0},
        {"word BNE",      0xad,0xd0,0x00b8,0x8000,1,0,0,0,0,0,0,0,1,0},
        {"word DP BPL",   0xa5,0x10,0x00b8,0x0001,1,0,0,0,0,0,0,0,1,0},
        {"word BMI",      0xad,0x30,0x00b8,0x8000,1,0,0,0,0,0,0,0,1,0},
        {"byte BPL",      0xad,0x10,0x00b8,0x007f,0,0,0,0,0,0,0,0,1,0},
        {"byte BMI",      0xad,0x30,0x00b8,0x0080,0,0,0,0,0,0,0,0,1,0},
        {"branch phase",  0xad,0xd0,0x00b8,0x0021,0,0,0,1,0,0,0,0,1,0},
        {"E page cross",  0xad,0xd0,0x00b8,0x0021,0,1,0,0,1,0,0,0,1,0},
        {"word boundary", 0xad,0xd0,0x1fff,0x0001,1,0,0,0,0,0,0,0,0,0},
        {"code boundary", 0xad,0xd0,0x00b8,0x0021,0,0,0,0,0,1,0,0,0,0},
        {"VBlank BPL",    0xad,0x10,0x4212,0x0000,0,0,0,0,0,0,0,0,1,0},
        {"VBlank BMI",    0xad,0x30,0x4212,0x0000,0,0,0,0,0,0,0,0,0,0},
        {"auto joy BPL",  0xad,0x10,0x4212,0x0000,0,0,0,0,0,0,0,0,1,1},
        {"VBlank BEQ",    0xad,0xf0,0x4212,0x0000,0,0,0,0,0,0,0,0,0,0},
        {"VBlank word",   0xad,0x10,0x4212,0x0000,1,0,0,0,0,0,0,0,0,0},
        {"flag NMI",      0xad,0xd0,0x00b8,0x0001,0,0,0,0,0,0,1,0,1,0},
        {"FastROM",       0xad,0xf0,0x00b8,0x0000,0,0,0,0,0,0,0,1,1,0},
        {"CMP wait",      0xad,0xf0,0x00b8,0x0021,0,0,1,0,0,0,0,0,1,0},
        {"not taken",     0xad,0xd0,0x00b8,0x0000,0,0,0,0,0,0,0,0,0,0},
    };
    for (const auto &f : fixtures)
    {
        constexpr unsigned frames = 3;
        std::unique_ptr<SnesStateT> states[2][frames];
        Uint32 machine[2][frames]; Uint8 bus[2][frames];
        const Uint32 prog = f.codeCross ? 0x1ffdu : f.pageCross ? 0x00fdu : 0;
        for (unsigned fast = 0; fast < 2; ++fast)
        {
            auto image = BuildSelfTestRom();
            std::vector<Uint8> code = {f.load, (Uint8)f.addr};
            if (f.load == 0xad) code.push_back((Uint8)(f.addr >> 8));
            if (f.compare) { code.push_back(0xc9); code.push_back((Uint8)f.value); }
            const unsigned branch = code.size();
            code.push_back(f.branch); code.push_back((Uint8)-(Int32)(branch + 2));
            code.push_back(0x80); code.push_back(0xfe);
            memcpy(image.data() + prog, code.data(), code.size());
            const Uint8 nmi[] = {0x9c,0xb8,0x00,0x40};
            memcpy(image.data()+0x200,nmi,sizeof(nmi));
            image[0x7fea]=0; image[0x7feb]=0x82;
            image[0x7ffa]=0; image[0x7ffb]=0x82;
            if (f.fastRom) ((SNRomInfoT *)&image[0x7fc0])->RomMakeup = 0x30;
            CMemFileIO file; file.Open(image.data(), (Uint32)image.size());
            SnesRom rom;
            if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE) return false;
            SnesSystem system; system.SetSnesRom(&rom); system.Reset();
            SNCpuT *cpu = system.GetCpu();
            cpu->Regs.rPC = 0x808000 + prog + (f.branchEntry ? branch : 0);
            cpu->Regs.rE = f.emulation;
            cpu->Regs.rP = SNCPU_FLAG_X | SNCPU_FLAG_I | (f.wide ? 0 : SNCPU_FLAG_M);
            cpu->Regs.rA.w = 0x5600; cpu->Regs.rDB = 0; cpu->Regs.rDP = 0; cpu->Regs.rS.w = 0x01ff;
            cpu->uSignal = 0;
            if (f.addr < 0x2000) {
                SNCPUWrite8(cpu,0x7e0000 + f.addr,(Uint8)f.value);
                if (f.wide) SNCPUWrite8(cpu,0x7e0001 + f.addr,(Uint8)(f.value >> 8));
            }
            if (f.nmi || f.joyEnable) SNCPUWrite8(cpu,0x004200,(f.nmi ? 0x80 : 0) | f.joyEnable);
            if (f.fastRom) SNCPUWrite8(cpu,0x00420d,1);
            Emu::SysInputT input = {};
            for (size_t i=1; i<EMUSYS_DEVICE_NUM; ++i) input.uPad[i]=EMUSYS_DEVICE_DISCONNECTED;
            g_RomLabWRAMPollFastPath = (Bool)fast; g_RomLabWRAMPollSkipped = 0;
            for (unsigned frame=0; frame<frames; ++frame) {
                system.ExecuteFrame(&input,NULL,NULL,Emu::System::MODE_ACCURATEDETERMINISTIC);
                states[fast][frame].reset(new SnesStateT); system.SaveState(states[fast][frame].get());
                machine[fast][frame]=cpu->uCpuCycleCount; bus[fast][frame]=cpu->uOpenBus;
            }
            if (fast) {
                if ((g_RomLabWRAMPollSkipped != 0) != f.skip) {
                    fprintf(stderr,"load poll %s unexpected count %llu\n",f.name,(unsigned long long)g_RomLabWRAMPollSkipped);
                    return false;
                }
                printf("load poll %s: %llu folded iterations\n",f.name,(unsigned long long)g_RomLabWRAMPollSkipped);
            }
        }
        for (unsigned frame=0;frame<frames;++frame) {
            if (memcmp(states[0][frame].get(),states[1][frame].get(),sizeof(SnesStateT)) ||
                machine[0][frame]!=machine[1][frame] || bus[0][frame]!=bus[1][frame]) {
                fprintf(stderr,"load poll mismatch %s f=%u machine=%u/%u bus=%02x/%02x\n",f.name,frame,
                        machine[0][frame],machine[1][frame],bus[0][frame],bus[1][frame]);
                return false;
            }
        }
    }
    g_RomLabWRAMPollFastPath=TRUE;
    puts("Ordinary CPU load/VBlank poll differential: PASS (21 fixtures, 63 frame states)");
    return true;
}

static bool CheckCpuSpanDifferential()
{
    // Long moves include overlapping ranges (where memmove would be wrong),
    // page/16-bit wraps, both directions, completion and in-progress state.
    struct Move {
        Uint8 opcode, srcBank, dstBank;
        Uint16 x, y, count;
        bool index8, active, ramCode;
    };
    const Move moves[] = {
        {0x54,0x80,0x7e,0x9000,0x0200,0x0fff,0,1,0},
        {0x54,0x7e,0x7e,0x0200,0x0201,0x0fff,0,1,0},
        {0x44,0x7e,0x7e,0x1800,0x17ff,0x0fff,0,1,0},
        {0x54,0x7e,0x7e,0x1ff0,0x3ff8,0x3fff,0,1,0},
        {0x44,0x7e,0x7f,0x0008,0x0004,0x1fff,0,1,0},
        {0x54,0x7e,0x7e,0xfff0,0xfff0,0x2fff,0,1,0},
        {0x54,0x7e,0x7f,0x0700,0x0900,0xffff,0,1,0},
        {0x54,0x7e,0x7f,0x0020,0x0021,0x0fff,1,0,0},
        {0x54,0x7e,0x7f,0x0400,0x0800,0x0fff,0,0,1},
    };
    constexpr unsigned frames = 3;
    for (unsigned fixture = 0; fixture < sizeof(moves)/sizeof(moves[0]) + 5; ++fixture)
    {
        std::unique_ptr<SnesStateT> states[2][frames];
        Uint8 bus[2][frames]; Uint32 machine[2][frames];
        const bool move = fixture < sizeof(moves)/sizeof(moves[0]);
        const unsigned apu = fixture - (unsigned)(sizeof(moves)/sizeof(moves[0]));
        for (unsigned fast = 0; fast < 2; ++fast)
        {
            auto image = BuildSelfTestRom();
            Uint8 code[] = {0xcd,0x40,0x21,0xd0,0xfb,0x80,0xfe};
            if (move) {
                code[0]=moves[fixture].opcode; code[1]=moves[fixture].dstBank;
                code[2]=moves[fixture].srcBank; code[3]=0x80; code[4]=0xfe;
            } else {
                if (apu == 1) code[1]=0x7c; // mirrored port zero
                if (apu == 2) code[3]=0xf0; // initially equal, later exits
                if (apu == 3) code[1]=0x41;
            }
            const Uint32 program = !move && apu == 3 ? 0xfdu : 0u;
            memcpy(image.data()+program, code, sizeof(code));
            for (unsigned i=0x1000; i<0x7000; ++i) image[i]=(Uint8)(i*37u+(i>>8));
            CMemFileIO file; file.Open(image.data(), (Uint32)image.size());
            SnesRom rom;
            if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE) return false;
            SnesSystem system; system.SetSnesRom(&rom); system.Reset();
            SNCpuT *cpu = system.GetCpu();
            for (unsigned i=0; i<0x20000; ++i)
                SNCPUWrite8(cpu,0x7e0000u+i,(Uint8)(i*13u+(i>>8)));
            cpu->Regs.rPC=0x808000u+program;
            cpu->Regs.rE=!move && apu==3; cpu->Regs.rP=SNCPU_FLAG_I | SNCPU_FLAG_M;
            cpu->Regs.rDB=0; cpu->Regs.rDP=0; cpu->Regs.rS.w=0x01ff; cpu->uSignal=0;
            if (move) {
                const Move &m=moves[fixture];
                cpu->Regs.rA.w=m.count; cpu->Regs.rX.w=m.x; cpu->Regs.rY.w=m.y;
                if (m.index8) cpu->Regs.rP|=SNCPU_FLAG_X;
                if (m.ramCode) {
                    cpu->Regs.rPC=0x7e0100;
                    for (unsigned j=0;j<sizeof(code);++j) SNCPUWrite8(cpu,0x7e0100+j,code[j]);
                }
            } else {
                cpu->Regs.rA.w=apu==2 ? 0 : 0x5a7b;
                if (apu==4) { // wide CMP stays on ordinary backend
                    cpu->Regs.rP &= ~SNCPU_FLAG_M;
                }
            }
            Emu::SysInputT input={};
            for (size_t i=1;i<EMUSYS_DEVICE_NUM;++i) input.uPad[i]=EMUSYS_DEVICE_DISCONNECTED;
            g_RomLabWRAMPollFastPath=(Bool)fast;
            g_RomLabBlockMoveBytes=g_RomLabAPUPollReads=0;
            for (unsigned frame=0;frame<frames;++frame) {
                system.ExecuteFrame(&input,NULL,NULL,Emu::System::MODE_ACCURATEDETERMINISTIC);
                states[fast][frame].reset(new SnesStateT); system.SaveState(states[fast][frame].get());
                machine[fast][frame]=cpu->uCpuCycleCount; bus[fast][frame]=cpu->uOpenBus;
            }
            if (fast) {
                if (move && ((g_RomLabBlockMoveBytes!=0)!=moves[fixture].active))
                    return fprintf(stderr,"block move span admission %u: %llu\n",fixture,
                        (unsigned long long)g_RomLabBlockMoveBytes), false;
                if (!move && apu!=2 && ((g_RomLabAPUPollReads!=0)!=(apu!=4)))
                    return fprintf(stderr,"APU poll span admission %u: %llu\n",apu,
                        (unsigned long long)g_RomLabAPUPollReads), false;
                printf("CPU span fixture %u: move=%llu reads=%llu\n",fixture,
                    (unsigned long long)g_RomLabBlockMoveBytes,(unsigned long long)g_RomLabAPUPollReads);
            }
        }
        for (unsigned frame=0;frame<frames;++frame)
            if (memcmp(states[0][frame].get(),states[1][frame].get(),sizeof(SnesStateT)) ||
                machine[0][frame]!=machine[1][frame] || bus[0][frame]!=bus[1][frame]) {
                fprintf(stderr,"CPU span mismatch fixture %u frame %u machine=%u/%u bus=%02x/%02x\n",
                    fixture,frame,machine[0][frame],machine[1][frame],bus[0][frame],bus[1][frame]);
                return false;
            }
    }
    g_RomLabWRAMPollFastPath=TRUE;
    puts("CPU block move/APU poll differential: PASS (14 fixtures, 42 frame states)");
    return true;
}

static bool CheckSCPUPollDifferential()
{
    // Compare against the real portable interpreter, not a synthetic cycle formula.
    for (int shared=0;shared<2;++shared)
    {
        std::unique_ptr<SnesStateT> states[2];
        Uint32 machine[2]; Uint8 openBus[2];
        for (int fast=0;fast<2;++fast)
        {
            std::vector<uint8_t> image=BuildSelfTestRom();
            auto *header=(SNRomInfoT *)&image[0x7FC0];
            header->RomMakeup=0x23; header->RomType=0x35; header->SRAMSize=3;
            image[0]=0xA5; image[1]=0; image[2]=0xF0; image[3]=0xFC;
            CMemFileIO file; file.Open(image.data(),(Uint32)image.size());
            SnesRom rom;
            if (rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE || rom.m_eMapping!=SNROM_MAPPING_SA1) return false;
            SnesSystem system; system.SetSnesRom(&rom); system.Reset();
            SNCpuT *cpu=system.GetCpu();
            const Uint8 vblank[]={0x2C,0x12,0x42,0xF0,0xFB,0x2C,0x12,0x42,0xD0,0xFB,0xE6,0x10,0x80,0xF2};
            const Uint8 iram[]={0xAF,0x02,0x30,0x00,0xF0,0xFA,0x80,0xF8};
            if (shared) {
                SNCPUWrite8(cpu,0x002203,0); SNCPUWrite8(cpu,0x002204,0x80);
                SNCPUWrite8(cpu,0x002200,0);
                for (unsigned i=0;i<sizeof(iram);++i) SNCPUWrite8(cpu,0x7E1000+i,iram[i]);
            } else for (unsigned i=0;i<sizeof(vblank);++i) SNCPUWrite8(cpu,0x7E1000+i,vblank[i]);
            cpu->Regs.rPC=0x7E1000; cpu->Regs.rE=0; cpu->Regs.rP=SNCPU_FLAG_M|SNCPU_FLAG_X|SNCPU_FLAG_I;
            cpu->Regs.rA.w=0x80; cpu->Regs.rDB=0; cpu->Regs.rDP=0;
            cpu->uSignal=0;
            Emu::SysInputT input={};
            for (size_t i=1;i<EMUSYS_DEVICE_NUM;++i) input.uPad[i]=EMUSYS_DEVICE_DISCONNECTED;
            g_RomLabSCPUPollFastPath=(Bool)fast; g_RomLabSCPUPollSkipped=0;
            for (int f=0;f<3;++f) system.ExecuteFrame(&input,NULL,NULL,Emu::System::MODE_ACCURATEDETERMINISTIC);
            if (fast && !g_RomLabSCPUPollSkipped) { fprintf(stderr,"poll fixture did not skip (%d)\n",shared); return false; }
            if (fast) printf("S-CPU polling fixture %s: %llu iterations skipped\n",shared?"I-RAM":"VBlank",(unsigned long long)g_RomLabSCPUPollSkipped);
            states[fast].reset(new SnesStateT); system.SaveState(states[fast].get());
            machine[fast]=cpu->uCpuCycleCount; openBus[fast]=cpu->uOpenBus;
        }
        // These counters describe slice partitioning, not emulated hardware.
        for (auto &state:states) { state->SA1.State.LastSliceCycles=0; state->SA1.State.ExecutionSlices=0; }
        g_RomLabSCPUPollFastPath=FALSE;
        if (memcmp(states[0].get(),states[1].get(),sizeof(SnesStateT)) || machine[0]!=machine[1] || openBus[0]!=openBus[1]) {
            fprintf(stderr,"poll differential mismatch (%d), machine %u/%u, openbus %02x/%02x\n",shared,machine[0],machine[1],openBus[0],openBus[1]);
            return false;
        }
    }
    puts("S-CPU polling differential: PASS"); return true;
}

static bool CheckSA1ROMPollDifferential()
{
    for (unsigned fixture=0; fixture<5; ++fixture) {
        std::unique_ptr<SnesStateT> states[2];
        Uint32 machine[2], conflicts[2]; Uint8 openBus[2];
        for (int fast=0;fast<2;++fast) {
            auto image=BuildSelfTestRom();
            auto *header=(SNRomInfoT *)&image[0x7fc0];
            header->RomMakeup=0x23; header->RomType=0x35; header->SRAMSize=3;
            const Uint8 sa1[]={0xea,0xea,0x80,0xfc};
            const Uint8 poll[]={0xa5,0x90,(Uint8)(fixture==2?0xd0:0xf0),0xfc};
            memcpy(image.data(),sa1,sizeof(sa1));
            memcpy(image.data()+0x100,poll,sizeof(poll));
            CMemFileIO file; file.Open(image.data(),(Uint32)image.size());
            SnesRom rom;
            if (rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE || rom.m_eMapping!=SNROM_MAPPING_SA1) return false;
            SnesSystem system; system.SetSnesRom(&rom); system.Reset();
            SNCpuT *cpu=system.GetCpu();
            SNCPUWrite8(cpu,0x002203,0); SNCPUWrite8(cpu,0x002204,0x80);
            SNCPUWrite8(cpu,0x002200,0);
            SNCPUWrite8(cpu,0x7e0090,fixture==2?0x80:0);
            cpu->Regs.rPC=(fixture==4?0x808100:0x008100)+(fixture==1?2:0);
            if (fixture==4) SNCPUWrite8(cpu,0x00420d,1);
            cpu->Regs.rE=0; cpu->Regs.rP=SNCPU_FLAG_M|SNCPU_FLAG_X|SNCPU_FLAG_I|SNCPU_FLAG_Z;
            cpu->Regs.rA.w=0x4200; cpu->Regs.rDB=0; cpu->Regs.rDP=fixture==3?0x3000:0;
            cpu->uSignal=0;
            Emu::SysInputT input={};
            for (size_t i=1;i<EMUSYS_DEVICE_NUM;++i) input.uPad[i]=EMUSYS_DEVICE_DISCONNECTED;
            g_RomLabSCPUPollFastPath=(Bool)fast; g_RomLabSCPUPollSkipped=0;
            for (int f=0;f<3;++f) system.ExecuteFrame(&input,NULL,NULL,Emu::System::MODE_ACCURATEDETERMINISTIC);
            if (fast && ((g_RomLabSCPUPollSkipped!=0)!=(fixture!=3))) {
                fprintf(stderr,"SA1 ROM poll admission %u: %llu\n", fixture,(unsigned long long)g_RomLabSCPUPollSkipped);
                return false;
            }
            states[fast].reset(new SnesStateT); system.SaveState(states[fast].get());
            machine[fast]=cpu->uCpuCycleCount; openBus[fast]=cpu->uOpenBus;
            conflicts[fast]=SNCPUSA1BusGetConflictTicks();
        }
        g_RomLabSCPUPollFastPath=FALSE;
        if (memcmp(states[0].get(),states[1].get(),sizeof(SnesStateT)) ||
            machine[0]!=machine[1] || openBus[0]!=openBus[1] || conflicts[0]!=conflicts[1]) {
            fprintf(stderr,"SA1 ROM poll differential %u machine=%u/%u open=%02x/%02x conflicts=%u/%u\n",
                    fixture,machine[0],machine[1],openBus[0],openBus[1],conflicts[0],conflicts[1]); return false;
        }
    }
    puts("SA1 ROM/private WRAM polling differential: PASS (5 fixtures)"); return true;
}

static bool CheckActiveSCPUPollDifferential()
{
    const Uint8 activeCode[]={0x18,0xFB,0xA9,0xFF,0x8D,0x2A,0x22,0xC2,0x10,0xA2,0xFF,0x7F,0xCA,0xD0,0xFD,
                              0xA9,0x81,0x85,0x02,0x85,0x4D,0xA9,0x80,0x8D,0x09,0x22,0xDB};
    const Uint8 longPoll[]={0xAF,0x02,0x30,0x00,0xF0,0xFA,0x80,0xFE};
    const Uint8 absPoll[]={0xAD,0x02,0x30,0xF0,0xFB,0x80,0xFE};
    const Uint8 dpPoll[]={0xA5,0x02,0xF0,0xFC,0x80,0xFE};
    const Uint8 doublePoll[]={0xA5,0x02,0xD0,0x04,0xA5,0x4D,0xF0,0xF8,0x80,0xFE};
    const Uint8 *code[]={longPoll,absPoll,dpPoll,doublePoll,doublePoll,longPoll,longPoll};
    const unsigned sizes[]={sizeof(longPoll),sizeof(absPoll),sizeof(dpPoll),sizeof(doublePoll),sizeof(doublePoll),sizeof(longPoll),sizeof(longPoll)};
    for (unsigned fixture=0;fixture<7;++fixture) {
        std::unique_ptr<SnesStateT> states[2];
        Uint32 machine[2]; Uint8 openBus[2];
        for (int fast=0;fast<2;++fast) {
            std::vector<uint8_t> image=BuildSelfTestRom();
            auto *header=(SNRomInfoT *)&image[0x7FC0];
            header->RomMakeup=0x23; header->RomType=0x35; header->SRAMSize=3;
            memcpy(image.data(),activeCode,sizeof(activeCode));
            // Native host IRQ handler: acknowledge the SA-1 request, then RTI.
            const Uint8 handler[]={0x48,0xA9,0x80,0x8D,0x02,0x22,0x68,0x40};
            memcpy(image.data()+0x100,handler,sizeof(handler));
            image[0x7FEE]=0x00; image[0x7FEF]=0x81;
            CMemFileIO file; file.Open(image.data(),(Uint32)image.size());
            SnesRom rom;
            if (rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE || rom.m_eMapping!=SNROM_MAPPING_SA1) return false;
            SnesSystem system; system.SetSnesRom(&rom); system.Reset();
            SNCpuT *cpu=system.GetCpu();
            SNCPUWrite8(cpu,0x002203,0); SNCPUWrite8(cpu,0x002204,0x80);
            SNCPUWrite8(cpu,0x002200,0);
            if (fixture>=5) SNCPUWrite8(cpu,0x002201,0x80);
            for (unsigned i=0;i<sizes[fixture];++i) SNCPUWrite8(cpu,0x7E1000+i,code[fixture][i]);
            cpu->Regs.rPC=0x7E1000+(fixture==4?6:0);
            cpu->Regs.rE=0; cpu->Regs.rP=SNCPU_FLAG_M|SNCPU_FLAG_X|SNCPU_FLAG_I|SNCPU_FLAG_Z;
            if (fixture==6) cpu->Regs.rP &= ~SNCPU_FLAG_I;
            cpu->Regs.rA.w=0x4200; cpu->Regs.rDB=0; cpu->Regs.rDP=0x3000; cpu->uSignal=0;
            Emu::SysInputT input={};
            for (size_t i=1;i<EMUSYS_DEVICE_NUM;++i) input.uPad[i]=EMUSYS_DEVICE_DISCONNECTED;
            g_RomLabSCPUPollFastPath=(Bool)fast; g_RomLabSCPUPollExecuted=0;
            for (int f=0;f<3;++f) system.ExecuteFrame(&input,NULL,NULL,Emu::System::MODE_ACCURATEDETERMINISTIC);
            if (fast && g_RomLabSCPUPollExecuted<1000) { fprintf(stderr,"active poll fixture %u did not execute\n",fixture); return false; }
            if (fast) printf("Active I-RAM poll fixture %u: %llu real reads\n",fixture,(unsigned long long)g_RomLabSCPUPollExecuted);
            states[fast].reset(new SnesStateT); system.SaveState(states[fast].get());
            machine[fast]=cpu->uCpuCycleCount; openBus[fast]=cpu->uOpenBus;
        }
        g_RomLabSCPUPollFastPath=FALSE;
        if (memcmp(states[0].get(),states[1].get(),sizeof(SnesStateT)) || machine[0]!=machine[1] || openBus[0]!=openBus[1]) {
            fprintf(stderr,"active poll differential mismatch (%u), machine %u/%u, openbus %02x/%02x\n",fixture,machine[0],machine[1],openBus[0],openBus[1]);
            return false;
        }
    }
    puts("Active I-RAM polling differential: PASS"); return true;
}

static bool CheckROMActiveSCPUPollDifferential()
{
    // Synthetic ROM load/branch with a running cartridge CPU that changes
    // I-RAM, including a possible interrupt during the trapped word.
    for (unsigned fixture=0;fixture<32;++fixture) {
        std::unique_ptr<SnesStateT> states[2];
        Uint32 machine[2],conflicts[2]; Uint8 bus[2];
        const bool word=(fixture&1)!=0, branch=(fixture&2)!=0;
        const bool fastRom=(fixture&4)!=0, irq=(fixture&8)!=0;
        const bool waitNonzero=(fixture&16)!=0;
        for (unsigned fast=0;fast<2;++fast) {
            auto image=BuildSelfTestRom();
            auto *header=(SNRomInfoT *)&image[0x7fc0];
            header->RomMakeup=0x23; header->RomType=0x35; header->SRAMSize=3;
            const Uint8 worker[]={0x18,0xfb,0xa9,0xff,0x8d,0x2a,0x22,
                0xc2,0x10,0xa2,0xff,0x7f,0xca,0xd0,0xfd,0xa9,(Uint8)(waitNonzero?0:0x80),
                0x85,(Uint8)(word?0x11:0x10),0xa9,0x81,0x8d,0x09,0x22,0xdb};
            const Uint8 poll[]={0xad,0x10,0x30,(Uint8)(waitNonzero?0xd0:0xf0),0xfb,0x80,0xfe};
            const Uint8 handler[]={0x48,0xe2,0x20,0xa9,0x80,0x8d,0x02,0x22,
                0xc2,0x20,0x68,0x40};
            const Uint8 handler8[]={0x48,0xa9,0x80,0x8d,0x02,0x22,0x68,0x40};
            memcpy(image.data(),worker,sizeof(worker));
            memcpy(image.data()+0x200,poll,sizeof(poll));
            if(word) memcpy(image.data()+0x100,handler,sizeof(handler));
            else memcpy(image.data()+0x100,handler8,sizeof(handler8));
            image[0x7fee]=0;image[0x7fef]=0x81;
            CMemFileIO file;file.Open(image.data(),(Uint32)image.size());
            SnesRom rom;
            if(rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE || rom.m_eMapping!=SNROM_MAPPING_SA1) return false;
            SnesSystem sys;sys.SetSnesRom(&rom);sys.Reset();
            SNCpuT *cpu=sys.GetCpu();
            SNCPUWrite8(cpu,0x002203,0);SNCPUWrite8(cpu,0x002204,0x80);SNCPUWrite8(cpu,0x002200,0);
            if(waitNonzero) {
                SNCPUWrite8(cpu,0x002229,0xff);
                SNCPUWrite8(cpu,word?0x003011:0x003010,0x80);
            }
            if(irq) SNCPUWrite8(cpu,0x002201,0x80);
            if(fastRom) SNCPUWrite8(cpu,0x00420d,1);
            cpu->Regs.rPC=(fastRom?0x808200:0x008200)+(branch?3:0);
            cpu->Regs.rE=0;cpu->Regs.rP=SNCPU_FLAG_X|(waitNonzero?0:SNCPU_FLAG_Z)|
                (word?0:SNCPU_FLAG_M)|(irq?0:SNCPU_FLAG_I);
            cpu->Regs.rA.w=0x4200;cpu->Regs.rDB=0;cpu->Regs.rDP=0;cpu->uSignal=0;
            Emu::SysInputT input={};
            for(size_t j=1;j<EMUSYS_DEVICE_NUM;++j) input.uPad[j]=EMUSYS_DEVICE_DISCONNECTED;
            g_RomLabSCPUPollFastPath=(Bool)fast;g_RomLabSCPUPollExecuted=0;
            for(unsigned f=0;f<3;++f)sys.ExecuteFrame(&input,NULL,NULL,Emu::System::MODE_ACCURATEDETERMINISTIC);
            if(fast && g_RomLabSCPUPollExecuted<100) {
                fprintf(stderr,"ROM active poll no admission %u: %llu\n",fixture,(unsigned long long)g_RomLabSCPUPollExecuted);
                return false;
            }
            states[fast].reset(new SnesStateT);sys.SaveState(states[fast].get());
            machine[fast]=cpu->uCpuCycleCount;bus[fast]=cpu->uOpenBus;conflicts[fast]=SNCPUSA1BusGetConflictTicks();
        }
        g_RomLabSCPUPollFastPath=FALSE;
        if(memcmp(states[0].get(),states[1].get(),sizeof(SnesStateT)) ||
            machine[0]!=machine[1] || bus[0]!=bus[1] || conflicts[0]!=conflicts[1]) {
            fprintf(stderr,"ROM active poll mismatch %u machine %u/%u bus %02x/%02x conflicts %u/%u\n",
                fixture,machine[0],machine[1],bus[0],bus[1],conflicts[0],conflicts[1]);
            return false;
        }
    }
    puts("ROM active S-CPU polling differential: PASS (32 fixtures)");return true;
}

static bool CheckWordSCPUPollDifferential()
{
    // Synthetic status and I-RAM waits in 16-bit accumulator mode.
    // Exercise low-bank mirrors, each branch phase and a changing watched
    // byte, with an optional IRQ while the host performs a trapped word.
    const Uint8 worker[]={0x18,0xfb,0xa9,0xff,0x8d,0x2a,0x22,0xc2,0x10,
        0xa2,0xff,0x7f,0xca,0xd0,0xfd,0xa9,0x80,0x85,0x11,0xa9,0x81,
        0x8d,0x09,0x22,0xdb};
    const Uint8 single[]={0x2c,0x10,0x30,0x10,0xfb,0x80,0xfe};
    const Uint8 pair[]={0x2c,0x00,0x23,0xf0,0xfb,0x2c,0x10,0x30,0x10,0xf6,0x80,0xfe};
    const Uint8 exitPair[]={0x2c,0x10,0x30,0x30,0x07,0x2c,0x00,0x23,0xf0,0xf6,0x80,0xfe,0x80,0xfe};
    for (unsigned fixture=0;fixture<12;++fixture) {
        std::unique_ptr<SnesStateT> states[2];
        Uint32 machine[2]; Uint8 bus[2];
        for (unsigned fast=0;fast<2;++fast) {
            auto image=BuildSelfTestRom();
            auto *header=(SNRomInfoT *)&image[0x7fc0];
            header->RomMakeup=0x23; header->RomType=0x35; header->SRAMSize=3;
            memcpy(image.data(),worker,sizeof(worker));
            const Uint8 irq[]={0x48,0xe2,0x20,0xa9,0x80,0x8d,0x02,0x22,0xc2,0x20,0x68,0x40};
            memcpy(image.data()+0x100,irq,sizeof(irq)); image[0x7fee]=0;image[0x7fef]=0x81;
            CMemFileIO file;file.Open(image.data(),(Uint32)image.size());
            SnesRom rom;
            if (rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE || rom.m_eMapping!=SNROM_MAPPING_SA1) return false;
            SnesSystem sys;sys.SetSnesRom(&rom);sys.Reset();
            SNCpuT *cpu=sys.GetCpu();
            SNCPUWrite8(cpu,0x002203,0); SNCPUWrite8(cpu,0x002204,0x80); SNCPUWrite8(cpu,0x002200,0);
            if (fixture>=9) SNCPUWrite8(cpu,0x002201,0x80);
            const unsigned kind=fixture%3;
            const Uint8 *code=kind==0?single:(kind==1?pair:exitPair);
            const unsigned len=kind==0?sizeof(single):(kind==1?sizeof(pair):sizeof(exitPair));
            const Uint32 pc=fixture<3?0x7e1000:(fixture<6?0x001000:0x801000);
            for (unsigned j=0;j<len;++j) SNCPUWrite8(cpu,0x7e1000+j,code[j]);
            cpu->Regs.rPC=pc+(fixture>=6?3:0); cpu->Regs.rE=0;
            cpu->Regs.rP=SNCPU_FLAG_X|SNCPU_FLAG_Z|(fixture<9?SNCPU_FLAG_I:0);
            cpu->Regs.rA.w=0x000f; cpu->Regs.rDB=0;cpu->Regs.rDP=0;cpu->uSignal=0;
            Emu::SysInputT input={};
            for (size_t j=1;j<EMUSYS_DEVICE_NUM;++j) input.uPad[j]=EMUSYS_DEVICE_DISCONNECTED;
            g_RomLabSCPUPollFastPath=(Bool)fast;g_RomLabSCPUPollExecuted=0;
            for (unsigned f=0;f<3;++f) sys.ExecuteFrame(&input,NULL,NULL,Emu::System::MODE_ACCURATEDETERMINISTIC);
            if (fast && g_RomLabSCPUPollExecuted<100) {
                fprintf(stderr,"word poll no admission %u: %llu\n",fixture,(unsigned long long)g_RomLabSCPUPollExecuted);return false;}
            states[fast].reset(new SnesStateT);sys.SaveState(states[fast].get());
            machine[fast]=cpu->uCpuCycleCount;bus[fast]=cpu->uOpenBus;
        }
        g_RomLabSCPUPollFastPath=FALSE;
        if (memcmp(states[0].get(),states[1].get(),sizeof(SnesStateT)) ||
            machine[0]!=machine[1] || bus[0]!=bus[1]) {
            fprintf(stderr,"word poll mismatch %u, machine %u/%u bus %02x/%02x\n",fixture,machine[0],machine[1],bus[0],bus[1]);return false;}
    }
    puts("16-bit active S-CPU polling differential: PASS (12 fixtures)"); return true;
}

static bool CheckSufamiAndPeripherals()
{
    using namespace SNSufami;
    std::vector<uint8_t> image(3*MiB,0xff);
    memcpy(image.data(),"BANDAI SFC-ADX",14);
    memcpy(image.data()+16,"SFC-ADX BACKUP",14);
    image[0x7ffc]=0; image[0x7ffd]=0x80;
    for(unsigned slot=1;slot<=2;++slot){
        uint8_t *r=image.data()+slot*MiB;
        memcpy(r,"BANDAI SFC-ADX",14);
        memcpy(r+16,"SYNTHETIC CART",14);
        r[0x36]=slot*2;r[0x37]=slot;
        r[0x100]=slot*17;
        r[0x8100]=slot*33;
    }
    CMemFileIO file;file.Open(image.data(),image.size());
    SnesRom rom;
    if(rom.LoadRom(&file)!=Emu::Rom::LOADERROR_NONE||rom.m_eMapping!=SNROM_MAPPING_SUFAMI||
       rom.GetSufamiROM(0)!=0x40000||rom.GetSufamiROM(1)!=0x80000||
       rom.GetSufamiRAM(0)!=2048||rom.GetSufamiRAM(1)!=4096)return false;
    SnesSystem sys;sys.SetSnesRom(&rom);sys.Reset();auto *cpu=sys.GetCpu();
    if(sys.GetSRAMBytes()!=6144||SNCPURead8(cpu,0x208100)!=17||
       SNCPURead8(cpu,0xa18100)!=33||SNCPURead8(cpu,0x288100)!=17||
       SNCPURead8(cpu,0xc08100)!=34||SNCPURead8(cpu,0x418100)!=66)return false;
    SNCPUWrite8(cpu,0x608123,0x9a);SNCPUWrite8(cpu,0x708123,0x6b);
    SNCPUWrite8(cpu,0x7e0123,0x42);
    auto saved=std::make_unique<SnesStateT>();sys.SaveState(saved.get());
    SNCPUWrite8(cpu,0xe18923,0);SNCPUWrite8(cpu,0xf19123,0);
    if(!sys.RestoreState(saved.get())||SNCPURead8(cpu,0xe18923)!=0x9a||
       SNCPURead8(cpu,0xf19123)!=0x6b||SNCPURead8(cpu,0x7e0123)!=0x42||
       sys.GetSRAMData()[0x123]!=0x9a||sys.GetSRAMData()[2048+0x123]!=0x6b)return false;
    using namespace SNPeripheral;
    return Detect("SUPER SCOPE 6")==Scope&&Detect("YOSHI'S SAFARI")==Scope&&
           Detect("MARIO PAINT")==Mouse&&Detect("LETHAL ENFORCERS")==Justifier&&
           Detect("NTT JRA PAT")==NTT&&Detect("QUIZ OH SUPER")==TwinTap&&
           Detect("SUPER MARIO KART")==Pad&&Detect(nullptr)==Pad;
}

static bool CheckMSU1()
{
    char dir[]="/tmp/revive-msu-XXXXXX";
    if(!mkdtemp(dir))return false;
    struct Cleanup{std::string path;~Cleanup(){std::filesystem::remove_all(path);}} cleanup{dir};
    std::string stem=std::string(dir)+"/fixture";
    auto write=[&](const std::string &p,const std::vector<uint8_t> &bytes){
        FILE *f=fopen(p.c_str(),"wb");if(!f)return false;
        bool ok=fwrite(bytes.data(),1,bytes.size(),f)==bytes.size();return fclose(f)==0&&ok;
    };
    std::vector<uint8_t> data(8193);
    for(unsigned i=0;i<data.size();++i)data[i]=uint8_t(i*3+7);
    std::vector<uint8_t> pcm={'M','S','U','1',1,0,0,0};
    for(int i=0;i<32;++i){
        const int samples[2]={10000+i*100,-10000-i*100};
        for(int v:samples){pcm.push_back(uint8_t(v));pcm.push_back(uint8_t(v>>8));}
    }
    if(!write(stem+".msu",data)||!write(stem+"-1.pcm",pcm))return false;
    SNMSU1 chip;if(!chip.Attach(stem.c_str()))return false;
    auto select=[&](unsigned t){chip.Write(4,t);chip.Write(5,t>>8);};
    for(unsigned i=0;i<6;++i)if(chip.Read(i+2)!="S-MSU1"[i])return false;
    chip.Write(0,255);chip.Write(1,15);chip.Write(2,0);chip.Write(3,0);
    if(chip.Read(1)!=data[4095]||chip.Read(1)!=data[4096])return false;
    select(2);if(!(chip.Read(0)&8))return false;select(1);
    if(chip.Read(0)&8)return false;
    chip.Write(6,255);chip.Write(7,3);
    int16_t l[16]={},r[16]={};l[0]=30000;r[0]=-30000;
    chip.Mix(l,r,1,32000);if(l[0]!=32767||r[0]!=-32768)return false;
    auto saved=chip.GetState();
    chip.Mix(l,r,16,32000);
    int16_t a[16]={},b[16]={};a[0]=32767;b[0]=-32768;
    if(!chip.Restore(saved))return false;
    chip.Mix(a,b,16,32000);
    if(memcmp(l,a,sizeof l)||memcmp(r,b,sizeof r))return false;
    chip.Mix(nullptr,nullptr,100,32000);
    if(!(chip.Read(0)&0x10))return false;
    chip.Write(7,4);if(chip.Read(0)&0x10)return false;
    select(1);if(chip.GetState().frame!=chip.GetState().resumeFrame)return false;
    chip.Write(7,1);chip.Mix(nullptr,nullptr,100,32000);
    if(chip.Read(0)&0x10)return false;
    // Real CPU register decoding and save-state stream cursor.
    auto image=BuildSelfTestRom();CMemFileIO io;io.Open(image.data(),image.size());
    SnesRom rom;if(rom.LoadRom(&io)!=Emu::Rom::LOADERROR_NONE)return false;
    SnesSystem sys;sys.SetSnesRom(&rom);sys.Reset();
    if(!sys.AttachMSU1(stem.c_str()))return false;
    auto *cpu=sys.GetCpu();
    if(SNCPURead8(cpu,0x802002)!='S')return false;
    SNCPUWrite8(cpu,0x002000,5);SNCPUWrite8(cpu,0x802003,0);
    auto state=std::make_unique<SnesStateT>();sys.SaveState(state.get());
    if(SNCPURead8(cpu,0x002001)!=data[5]||!sys.RestoreState(state.get())||
       SNCPURead8(cpu,0x802001)!=data[5])return false;
    return true;
}

static int SelfTestCommand()
{
    if(!CheckSufamiAndPeripherals()){fprintf(stderr,"Sufami/input integration failed\n");return 1;}
    puts("Sufami Turbo cartridge slots, SRAM mirrors, state and automatic input: PASS");
    if(!CheckMSU1()){fprintf(stderr,"MSU-1 integration failed\n");return 1;}
    puts("MSU-1 registers, data stream, PCM loop/mix/resume and state: PASS");
    if (!CheckCX4Bus()) { fprintf(stderr, "CX4 bus/state integration failed\n"); return 1; }
    puts("CX4 header, mirrored bus, ROM DMA and versioned state: PASS");
    if (!CheckST010Bus()) { fprintf(stderr, "ST010 bus integration failed\n"); return 1; }
    puts("SETA/ST010/ST011/ST018 cartridge detection, bus mirrors and savestate: PASS");
    if (!CheckSPC7110Bus()) { fprintf(stderr, "SPC7110 bus integration failed\n"); return 1; }
    puts("SPC7110 2/3/5 MiB cartridge maps, decompression and RTC state: PASS");
    if (!CheckDSP3Bus()) { fprintf(stderr, "DSP-3 bus integration failed\n"); return 1; }
    puts("DSP-3 cartridge detection, stream, map and savestate: PASS");
    if (!CheckDSP4Bus()) { fprintf(stderr, "DSP-4 bus integration failed\n"); return 1; }
    if (!CheckDSP4RasterIRQ()) { fprintf(stderr, "DSP-4 raster IRQ failed\n"); return 1; }
    if (!CheckGenericRasterIRQ()) { fprintf(stderr, "Generic raster IRQ failed\n"); return 1; }
    if (!CheckPlainWordDifferential()) return 1;
    if (!CheckWRAMPollDifferential() || !CheckLoadPollDifferential() || !CheckCpuSpanDifferential() || !CheckSA1ROMPollDifferential() || !CheckActiveSCPUPollDifferential() || !CheckROMActiveSCPUPollDifferential() || !CheckWordSCPUPollDifferential() || !CheckSCPUPollDifferential()) return 1;
    if (!CheckEmptyMathRendering()) return 1;
    if (!CheckBGFineXRendering()) return 1;
    if (!CheckMappedVRAMDMA() || !CheckMappedMemoryDMA() || !CheckMDMABusOrdering() || !CheckMDMAPPUTimedSource()) return 1;
    if (!SnesPPUCheckOffset8Row()) return 1;
    puts("OPT default row: PASS (270336 tile descriptors; scalar pixel-coordinate reference)");
    if (!CheckOptMapPolicy() || !CheckOptLineRendering()) return 1;
    if (!CheckEarlyNormalRendering() || !CheckBGScrollRendering() || !CheckScanlineMetadata())
        return 1;
    if (!CheckSDD1MapAndSpeed())
    {
        fprintf(stderr, "ROM Lab self-test: S-DD1 map/FastROM timing failed\n");
        return 1;
    }

    if (!CheckExHiRomSramMirrors())
    {
        fprintf(stderr, "ROM Lab self-test: ExHiROM SRAM mirrors failed\n");
        return 1;
    }

    if (!CheckSRAM128KBoardMap())
    {
        fprintf(stderr, "ROM Lab self-test: 128-KiB SRAM board map failed\n");
        return 1;
    }

    if (!CheckDezaemonStandardSramMap())
    {
        fprintf(stderr, "ROM Lab self-test: Dezaemon standard LoROM SRAM map failed\n");
        return 1;
    }

    if (!CheckNoMAD1Map())
    {
        fprintf(stderr, "ROM Lab self-test: NoMAD1 full-bank SRAM map failed\n");
        return 1;
    }

    if (!CheckSuperScopeBeamLatch())
    {
        fprintf(stderr, "ROM Lab self-test: Super Scope beam latch failed\n");
        return 1;
    }

    if (!CheckJustifierBeamLatch())
    {
        fprintf(stderr, "ROM Lab self-test: Justifier beam latch failed\n");
        return 1;
    }

    std::vector<uint8_t> image = BuildSelfTestRom();
    CMemFileIO file;
    file.Open(image.data(), (Uint32)image.size());
    SnesRom rom;
    if (rom.LoadRom(&file) != Emu::Rom::LOADERROR_NONE)
    {
        fprintf(stderr, "ROM Lab self-test: synthetic ROM did not load\n");
        return 1;
    }

    SnesSystem system;
    system.SetSnesRom(&rom);
    system.Reset();
    Emu::SysInputT input;
    input.uPad[0] = 0;
    for (size_t i = 1; i < EMUSYS_DEVICE_NUM; ++i)
        input.uPad[i] = EMUSYS_DEVICE_DISCONNECTED;

    system.ExecuteFrame(&input, NULL, NULL,
                        Emu::System::MODE_ACCURATEDETERMINISTIC);
    system.ExecuteFrame(&input, NULL, NULL,
                        Emu::System::MODE_ACCURATEDETERMINISTIC);
    std::unique_ptr<SnesStateT> checkpoint(new SnesStateT);
    std::unique_ptr<SnesStateT> expected(new SnesStateT);
    std::unique_ptr<SnesStateT> actual(new SnesStateT);
    system.SaveState(checkpoint.get());
    if (checkpoint->CPU.Regs.rPC == 0x008000u ||
        checkpoint->SPC.Regs.rPC == 0xFFC0u)
    {
        fprintf(stderr,
                "ROM Lab self-test: CPU executor did not advance the core\n");
        return 1;
    }
    system.ExecuteFrame(&input, NULL, NULL,
                        Emu::System::MODE_ACCURATEDETERMINISTIC);
    system.ExecuteFrame(&input, NULL, NULL,
                        Emu::System::MODE_ACCURATEDETERMINISTIC);
    system.SaveState(expected.get());
    if (!system.RestoreState(checkpoint.get()))
    {
        fprintf(stderr, "ROM Lab self-test: state restore failed\n");
        return 1;
    }
    system.ExecuteFrame(&input, NULL, NULL,
                        Emu::System::MODE_ACCURATEDETERMINISTIC);
    system.ExecuteFrame(&input, NULL, NULL,
                        Emu::System::MODE_ACCURATEDETERMINISTIC);
    system.SaveState(actual.get());
    if (memcmp(expected.get(), actual.get(), sizeof(SnesStateT)))
    {
        fprintf(stderr, "ROM Lab self-test: replay state diverged\n");
        return 1;
    }

    const uint64_t stamp = (uint64_t)
        std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path base = std::filesystem::temp_directory_path() /
        ("snesticle-romlab-selftest-" + std::to_string(stamp));
    std::filesystem::path romPath = base;
    std::filesystem::path moviePath = base;
    std::filesystem::path tracePath = base;
    std::filesystem::path statePath = base;
    std::filesystem::path rawStatePath = base;
    romPath += ".sfc";
    moviePath += ".input";
    tracePath += ".jsonl";
    statePath += ".state";
    rawStatePath += ".raw.state";
    std::vector<std::filesystem::path> temporary = {
        romPath, moviePath, tracePath, statePath, rawStatePath
    };
    auto cleanup = [&temporary]() {
        std::error_code ignored;
        for (size_t i = 0; i < temporary.size(); ++i)
            std::filesystem::remove(temporary[i], ignored);
    };
    auto fail = [&cleanup](const std::string &message) {
        cleanup();
        fprintf(stderr, "ROM Lab self-test: %s\n", message.c_str());
        return 1;
    };

    FILE *romFile = fopen(romPath.string().c_str(), "wb");
    bool romWritten = romFile &&
        fwrite(image.data(), 1, image.size(), romFile) == image.size();
    if (romFile && fclose(romFile)) romWritten = false;
    if (!romWritten)
    {
        return fail("cannot create temporary synthetic ROM");
    }
    FILE *movieFile = fopen(moviePath.string().c_str(), "wb");
    bool movieWritten = movieFile &&
        fputs("0 A+B\n2 NONE\n3 A\n4 B\n5 0x8000\n", movieFile) >= 0;
    if (movieFile && fclose(movieFile)) movieWritten = false;
    if (!movieWritten)
    {
        return fail("cannot create temporary input movie");
    }

    std::string error;
    SnesRom diskRom;
    if (!OpenRom(romPath.string(), &diskRom, &error))
        return fail(error);
    InputMovie diskMovie;
    if (!diskMovie.Load(moviePath.string(), &error))
        return fail(error);
    if (diskMovie.Get(0).uPad[0] != (SNESIO_JOY_A | SNESIO_JOY_B) ||
        diskMovie.Get(1).uPad[0] != (SNESIO_JOY_A | SNESIO_JOY_B) ||
        diskMovie.Get(2).uPad[0] != 0 ||
        diskMovie.Get(3).uPad[0] != SNESIO_JOY_A ||
        diskMovie.Get(4).uPad[0] != SNESIO_JOY_B ||
        diskMovie.Get(5).uPad[0] != SNESIO_JOY_B)
        return fail("input movie did not preserve sparse controller state");

    Options options;
    options.RomPath = romPath.string();
    options.InputPath = moviePath.string();
    options.Frames = 5;
    options.StallWindow = 0;
    std::unique_ptr<SnesStateT> initial(new SnesStateT);
    if (!PrepareInitialState(diskRom, options, initial.get(), &error))
        return fail(error);

    FILE *traceFile = fopen(tracePath.string().c_str(), "wb");
    RomLabStateIO::RomIdentity identity = RomLabStateIO::Identify(diskRom);
    if (!traceFile || !RomLabWriteTraceHeader(traceFile,
            diskRom.GetRomTitle() ? diskRom.GetRomTitle() : "",
            diskRom.GetMapperName() ? diskRom.GetMapperName() : "",
            "NTSC", identity.CRC32, identity.Bytes, identity.Flags,
            (uint32_t)sizeof(SnesStateT), true, &error))
    {
        if (traceFile) fclose(traceFile);
        return fail(error.empty() ? "cannot create trace" : error);
    }
    RunResult first = RunOnce(diskRom, options, *initial, diskMovie,
                              NULL, traceFile, &error);
    if (error.empty())
        RomLabWriteTraceSummary(traceFile, first.Records.size(),
            first.CoreNanoseconds, false, 0, false, &error);
    if (fclose(traceFile) && error.empty())
        error = "cannot close trace";
    if (!error.empty() || first.Records.size() != options.Frames)
        return fail(error.empty() ? "whole-core run returned too few frames" : error);
    if (!first.Records[0].Instructions.CpuInstructions ||
        !first.Records[0].Instructions.SpcInstructions)
        return fail("whole-core trace recorded zero executed instructions");

    std::vector<RomLabFrameRecord> loadedTrace;
    uint32_t loadedCRC = 0;
    if (!RomLabLoadTrace(tracePath.string(), &loadedTrace, &loadedCRC, &error) ||
        loadedCRC != identity.CRC32 || loadedTrace.size() != first.Records.size() ||
        !RomLabCompareFrames(first.Records[0], loadedTrace[0]).empty())
        return fail(error.empty() ? "trace round-trip mismatch" : error);

    if (!RomLabStateIO::SaveRawState(rawStatePath.string(), *first.FinalState,
                                     &error) ||
        !RomLabStateIO::SaveStateFile(statePath.string(), identity,
                                      *first.FinalState, 0, 1, &error))
        return fail(error);
    std::unique_ptr<SnesStateT> loadedState(new SnesStateT);
    if (!RomLabStateIO::LoadState(statePath.string(), identity, false,
                                  loadedState.get(), &error) ||
        memcmp(first.FinalState.get(), loadedState.get(), sizeof(SnesStateT)))
        return fail(error.empty() ? "state container round-trip mismatch" : error);
    if (!RomLabStateIO::LoadState(rawStatePath.string(), identity, false,
                                  loadedState.get(), &error) ||
        memcmp(first.FinalState.get(), loadedState.get(), sizeof(SnesStateT)))
        return fail(error.empty() ? "raw state round-trip mismatch" : error);

    RunResult second = RunOnce(diskRom, options, *initial, diskMovie,
                               &loadedTrace, NULL, &error);
    if (!error.empty() || second.Diverged ||
        second.Records.size() != first.Records.size())
        return fail(error.empty() ? "deterministic trace replay diverged" : error);

    // Exercise the real mixer path (default CPU/PPU traces stay silent).
    Options audioOptions=options;
    audioOptions.AudioAudit=true;
    audioOptions.Frames=60;
    RunResult audioFirst=RunOnce(diskRom,audioOptions,*initial,diskMovie,
                                  NULL,NULL,&error);
    RunResult audioSecond=RunOnce(diskRom,audioOptions,*initial,diskMovie,
                                   &audioFirst.Records,NULL,&error);
    if (!error.empty() || audioSecond.Diverged ||
        audioFirst.Audio.Frames!=32000 ||
        audioSecond.Audio.Frames!=audioFirst.Audio.Frames ||
        audioSecond.Audio.Hash!=audioFirst.Audio.Hash)
        return fail(error.empty() ? "native PCM audit sample count/hash mismatch" : error);
    puts("ROM Lab native PCM audit: 32000 stereo frames, deterministic hash PASS");

    cleanup();
    printf("ROM Lab self-test: PASS (state-bytes=%zu frame=%u CPU=%06X SPC=%04X)\n",
           sizeof(SnesStateT), actual->uFrame,
           actual->CPU.Regs.rPC & 0xFFFFFFu, actual->SPC.Regs.rPC);
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
	/* The PS2 frontend selects its CPU backends before entering the main
	   loop. ROM Lab has no frontend, so select the same portable executors
	   explicitly; otherwise the library defaults merely consume each slice
	   without executing a single instruction. */
	SNCPUSetExecuteFunc(SNCPUExecute_C);
	SNSPCSetExecuteFunc(SNSPCExecute_C);

	/* The PS2 frontend builds this 15-bit-to-RGB table during boot. ROM Lab
	   uses the same portable renderer directly, so initialise the table here
	   before any frame can be captured. The original profile preserves the
	   emulator's established RGB output. */
	SNPPUColorCalibT calib = { 0.9f, 20.0f, 0.2f };
	SNPPUColorSetProfile(SNPPU_COLOR_PROFILE_ORIGINAL);
	SNPPUColorCalibrate(&calib);

    if (argc < 2)
    {
        Usage(argv[0]);
        return 2;
    }
    const char *disablePlainWords = getenv("ROMLAB_DISABLE_PLAIN_WORDS");
    if (disablePlainWords && strcmp(disablePlainWords, "1") == 0)
        g_RomLabPlainWords = FALSE;
    const char *disableScanlineMeta = getenv("ROMLAB_DISABLE_SCANLINE_META_CACHE");
    if (disableScanlineMeta && strcmp(disableScanlineMeta, "1") == 0)
        g_RomLabScanlineMetaCache = FALSE;
    const char *disableBGBorrow = getenv("ROMLAB_DISABLE_BG_BORROW");
    if (disableBGBorrow && strcmp(disableBGBorrow, "1") == 0)
        g_RomLabBGBorrowPixels = FALSE;
    const char *disableEarlyBG = getenv("ROMLAB_DISABLE_EARLY_BG");
    if (disableEarlyBG && strcmp(disableEarlyBG, "1") == 0)
        g_RomLabEarlyBGCache = FALSE;
    const char *disableWRAMPoll = getenv("ROMLAB_DISABLE_WRAM_POLL");
    if (disableWRAMPoll && strcmp(disableWRAMPoll, "1") == 0)
        g_RomLabWRAMPollFastPath = FALSE;
    std::string command = argv[1];
    if (command == "self-test")
        return SelfTestCommand();
    if (command == "diff")
    {
        if (argc != 4)
        {
            Usage(argv[0]);
            return 2;
        }
        return DiffCommand(argv[2], argv[3]);
    }
    if (command == "run")
    {
        Options options;
        if (!ParseRunOptions(argc, argv, 2, &options))
        {
            Usage(argv[0]);
            return 2;
        }
        return RunCommand(options);
    }
    if (command == "--help" || command == "-h" || command == "help")
    {
        Usage(argv[0]);
        return 0;
    }

    /* Compact compatibility form: romlab GAME.sfc [FRAMES]. */
    Options options;
    options.RomPath = command;
    if (argc >= 3 && !ParseUnsigned(argv[2], &options.Frames))
    {
        Usage(argv[0]);
        return 2;
    }
    if (argc > 3)
    {
        Usage(argv[0]);
        return 2;
    }
    return RunCommand(options);
}
