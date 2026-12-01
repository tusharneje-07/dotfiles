#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <unistd.h>

namespace {

constexpr int kCoordinateMax = 1499;
constexpr int kCoordinateCenter = 750;

volatile std::sig_atomic_t gRunning = 1;
void handleSignal(int) { gRunning = 0; }

enum class OutputFormat { Ascii, Pango };

struct RgbColor {
    int red = 85;
    int green = 204;
    int blue = 255;
    std::string hex = "#55ccff";
};

struct Config {
    OutputFormat outputFormat = OutputFormat::Ascii;
    std::string colorFile = "color.txt";
    bool colorFileProvided = false;
    bool once = false;
    bool noColor = false;
    bool pointProvided = false;
    bool randomMode = false;
    bool randomOnceMode = false;
    int intervalMs = 100;
    int randomIntervalMs = 1000;
    int fixedX = kCoordinateCenter;
    int fixedY = kCoordinateCenter;
};

void printUsage(const char* program) {
    std::cerr
        << "Usage:\n"
        << "  " << program << " ascii|pango [options]\n\n"
        << "Fast modes (no OpenCV libraries or cameras are loaded):\n"
        << "  --random MS          Random iris position every MS milliseconds\n"
        << "  --random-once        Print one random frame and exit\n"
        << "  --point X Y          Render a fixed 0..1499 point\n"
        << "  --once               Print one frame and exit (with --point)\n"
        << "  --interval-ms MS     Fixed-point redraw interval (default: 100)\n"
        << "  --color-file PATH    Color settings file (default: color.txt)\n"
        << "  --no-color           Disable ANSI color for ASCII terminal output\n\n"
        << "Camera mode is handled by the separate eye_tracker-camera backend.\n"
        << "Build it with: make camera\n"
        << "Example camera command:\n"
        << "  " << program << " ascii --device /dev/video0 --ir-device /dev/video2 --debug\n";
}

bool parseInt(const char* value, int& result) {
    try {
        std::size_t consumed = 0;
        const std::string text(value);
        const int parsed = std::stoi(text, &consumed);
        if (consumed != text.size()) return false;
        result = parsed;
        return true;
    } catch (...) { return false; }
}

std::string trim(const std::string& value) {
    const auto first = std::find_if_not(value.begin(), value.end(),
        [](unsigned char ch) { return std::isspace(ch) != 0; });
    if (first == value.end()) {
        return {};
    }
    const auto last = std::find_if_not(value.rbegin(), value.rend(),
        [](unsigned char ch) { return std::isspace(ch) != 0; }).base();
    return std::string(first, last);
}

bool parseHexColor(const std::string& value, RgbColor& color) {
    if (value.size() != 7 || value.front() != '#') {
        return false;
    }
    auto hexDigit = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    int values[6]{};
    for (std::size_t i = 0; i < 6; ++i) {
        values[i] = hexDigit(value[i + 1]);
        if (values[i] < 0) {
            return false;
        }
    }
    color.red = values[0] * 16 + values[1];
    color.green = values[2] * 16 + values[3];
    color.blue = values[4] * 16 + values[5];
    color.hex = value;
    std::transform(color.hex.begin(), color.hex.end(), color.hex.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return true;
}


bool loadColorConfig(const Config& config, RgbColor& irisColor) {
    std::string loadedPath = config.colorFile;
    std::ifstream input(loadedPath);

    // Resolve the default color file beside the executable if the current
    // working directory does not contain it.
    if (!input && !config.colorFileProvided && config.colorFile == "color.txt") {
        char executablePath[4096] = {};
        const ssize_t length = ::readlink("/proc/self/exe", executablePath,
                                         sizeof(executablePath) - 1);
        if (length > 0) {
            const std::string executable(executablePath, static_cast<std::size_t>(length));
            const auto slash = executable.find_last_of('/');
            if (slash != std::string::npos) {
                loadedPath = executable.substr(0, slash + 1) + "color.txt";
                input.clear();
                input.open(loadedPath);
            }
        }
    }

    if (!input) {
        std::cerr << "Could not open color file '" << config.colorFile << "'.\n"
                  << "Place color.txt in the working directory or beside eye_tracker,\n"
                  << "or pass --color-file PATH.\n";
        return false;
    }

    bool found = false;
    std::string line;
    int lineNumber = 0;
    while (std::getline(input, line)) {
        ++lineNumber;
        line = trim(line);
        if (line.empty() || line.rfind(";", 0) == 0 || line.rfind("//", 0) == 0)
            continue;

        std::string value;
        const auto equals = line.find('=');
        if (equals != std::string::npos) {
            std::string key = trim(line.substr(0, equals));
            value = trim(line.substr(equals + 1));
            std::transform(key.begin(), key.end(), key.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (key != "iris" && key != "iris_color" && key != "color") {
                std::cerr << loadedPath << ':' << lineNumber
                          << ": unknown setting '" << key << "'.\n";
                return false;
            }
        } else {
            value = line;
            if (!line.empty() && line.front() == '#' && line.size() != 7) continue;
        }

        RgbColor parsed;
        if (!parseHexColor(value, parsed)) {
            std::cerr << loadedPath << ':' << lineNumber
                      << ": invalid color '" << value << "'. Use #RRGGBB.\n";
            return false;
        }
        irisColor = parsed;
        found = true;
    }

    if (!found) {
        std::cerr << "No iris color found in '" << loadedPath
                  << "'. Add: iris=#55ccff\n";
        return false;
    }
    return true;
}

void appendUtf8(std::string& output, char32_t codepoint) {
    if (codepoint <= 0x7F) {
        output.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        output.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        output.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        output.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        output.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
}

// Braille characters are 2 columns by 4 rows of dots. Working at this dot
// level lets us move the original iris patterns without drawing replacement
// symbols or shifting the surrounding eye artwork.
using DotMap = std::vector<std::vector<std::uint8_t>>;

constexpr int kBrailleCellWidth = 2;
constexpr int kBrailleCellHeight = 4;
constexpr int kIrisWidth = 4;   // Two original Braille characters.
constexpr int kIrisHeight = 4;  // One original Braille text row.
constexpr int kIrisSourceRow = 4;
constexpr int kLeftIrisSourceColumn = 6;   // Original glyphs: ⠛⠃
constexpr int kRightIrisSourceColumn = 27; // Original glyphs: ⠿⠃
constexpr int kMaxIrisHorizontalShift = 3;
constexpr int kMaxIrisVerticalShift = 3;

// The eight Braille dots, in Unicode Braille bit order (dots 1 through 8).
constexpr std::array<int, 8> kBrailleDotX = {0, 0, 0, 1, 1, 1, 0, 1};
constexpr std::array<int, 8> kBrailleDotY = {0, 1, 2, 0, 1, 2, 3, 3};

struct IrisPattern {
    DotMap dots;
    int sourceX = 0;
    int sourceY = 0;
};

struct EyeBounds {
    // Pixel-dot coordinates. Right/bottom are exclusive.
    int left;
    int top;
    int right;
    int bottom;
};

DotMap decodeBrailleArt(std::array<std::u32string, 7>& art,
                        std::size_t& characterWidth) {
    characterWidth = 0;
    for (const auto& line : art) {
        characterWidth = std::max(characterWidth, line.size());
    }
    for (auto& line : art) {
        line.resize(characterWidth, U'⠀');
    }

    const int pixelWidth = static_cast<int>(characterWidth) * kBrailleCellWidth;
    const int pixelHeight = static_cast<int>(art.size()) * kBrailleCellHeight;
    DotMap pixels(pixelHeight, std::vector<std::uint8_t>(pixelWidth, 0));

    for (std::size_t textRow = 0; textRow < art.size(); ++textRow) {
        for (std::size_t textColumn = 0; textColumn < characterWidth; ++textColumn) {
            const char32_t codepoint = art[textRow][textColumn];
            if (codepoint < 0x2800 || codepoint > 0x28FF) {
                continue;
            }

            const unsigned int brailleBits =
                static_cast<unsigned int>(codepoint - 0x2800);
            for (std::size_t bit = 0; bit < kBrailleDotX.size(); ++bit) {
                if ((brailleBits & (1U << bit)) == 0) {
                    continue;
                }

                const int pixelX = static_cast<int>(textColumn) * kBrailleCellWidth +
                                   kBrailleDotX[bit];
                const int pixelY = static_cast<int>(textRow) * kBrailleCellHeight +
                                   kBrailleDotY[bit];
                pixels[pixelY][pixelX] = 1;
            }
        }
    }
    return pixels;
}

IrisPattern extractIris(const DotMap& pixels, int sourceColumn) {
    IrisPattern iris;
    iris.sourceX = sourceColumn * kBrailleCellWidth;
    iris.sourceY = kIrisSourceRow * kBrailleCellHeight;
    iris.dots.assign(kIrisHeight, std::vector<std::uint8_t>(kIrisWidth, 0));

    for (int y = 0; y < kIrisHeight; ++y) {
        for (int x = 0; x < kIrisWidth; ++x) {
            iris.dots[y][x] = pixels[iris.sourceY + y][iris.sourceX + x];
        }
    }
    return iris;
}

void eraseIris(DotMap& pixels, const IrisPattern& iris) {
    for (int y = 0; y < kIrisHeight; ++y) {
        for (int x = 0; x < kIrisWidth; ++x) {
            if (iris.dots[y][x] != 0) {
                pixels[iris.sourceY + y][iris.sourceX + x] = 0;
            }
        }
    }
}

bool canPlaceIris(const DotMap& staticArt,
                  const IrisPattern& iris,
                  int targetX,
                  int targetY,
                  const EyeBounds& bounds) {
    if (targetX < bounds.left || targetY < bounds.top ||
        targetX + kIrisWidth > bounds.right ||
        targetY + kIrisHeight > bounds.bottom) {
        return false;
    }

    for (int y = 0; y < kIrisHeight; ++y) {
        for (int x = 0; x < kIrisWidth; ++x) {
            if (iris.dots[y][x] != 0 &&
                staticArt[targetY + y][targetX + x] != 0) {
                return false;
            }
        }
    }
    return true;
}

std::pair<int, int> findIrisPosition(const DotMap& staticArt,
                                    const IrisPattern& iris,
                                    int desiredDx,
                                    int desiredDy,
                                    const EyeBounds& bounds) {
    int bestX = iris.sourceX;
    int bestY = iris.sourceY;
    int bestScore = std::numeric_limits<int>::max();
    int bestTravel = std::numeric_limits<int>::max();

    const int firstX = std::max(bounds.left,
                                iris.sourceX - kMaxIrisHorizontalShift);
    const int lastX = std::min(bounds.right - kIrisWidth,
                               iris.sourceX + kMaxIrisHorizontalShift);
    const int firstY = std::max(bounds.top,
                                iris.sourceY - kMaxIrisVerticalShift);
    const int lastY = std::min(bounds.bottom - kIrisHeight,
                               iris.sourceY + kMaxIrisVerticalShift);

    for (int targetY = firstY; targetY <= lastY; ++targetY) {
        for (int targetX = firstX; targetX <= lastX; ++targetX) {
            if (!canPlaceIris(staticArt, iris, targetX, targetY, bounds)) {
                continue;
            }

            const int dx = targetX - iris.sourceX;
            const int dy = targetY - iris.sourceY;
            const int errorX = dx - desiredDx;
            const int errorY = dy - desiredDy;
            const int score = errorX * errorX + errorY * errorY;
            const int travel = std::abs(dx) + std::abs(dy);

            if (score < bestScore || (score == bestScore && travel < bestTravel)) {
                bestScore = score;
                bestTravel = travel;
                bestX = targetX;
                bestY = targetY;
            }
        }
    }

    return {bestX, bestY};
}

void placeIris(DotMap& pixels,
               DotMap& irisMask,
               const IrisPattern& iris,
               int targetX,
               int targetY) {
    for (int y = 0; y < kIrisHeight; ++y) {
        for (int x = 0; x < kIrisWidth; ++x) {
            if (iris.dots[y][x] == 0) {
                continue;
            }
            pixels[targetY + y][targetX + x] = 1;
            irisMask[targetY + y][targetX + x] = 1;
        }
    }
}

std::string encodeBrailleArt(const DotMap& pixels,
                             const DotMap& irisMask,
                             OutputFormat format,
                             const RgbColor& irisColor,
                             bool ansiColor) {
    std::string output;
    const std::size_t pixelHeight = pixels.size();
    const std::size_t pixelWidth = pixels.empty() ? 0 : pixels.front().size();
    const std::size_t textRows = pixelHeight / kBrailleCellHeight;
    const std::size_t textColumns = pixelWidth / kBrailleCellWidth;
    output.reserve((textColumns * 3 + 32) * textRows);

    for (std::size_t textRow = 0; textRow < textRows; ++textRow) {
        bool pangoSpanOpen = false;
        for (std::size_t textColumn = 0; textColumn < textColumns; ++textColumn) {
            unsigned int brailleBits = 0;
            bool containsIris = false;

            for (std::size_t bit = 0; bit < kBrailleDotX.size(); ++bit) {
                const std::size_t px = textColumn * kBrailleCellWidth +
                                       static_cast<std::size_t>(kBrailleDotX[bit]);
                const std::size_t py = textRow * kBrailleCellHeight +
                                       static_cast<std::size_t>(kBrailleDotY[bit]);
                if (pixels[py][px] != 0) {
                    brailleBits |= (1U << bit);
                }
                if (irisMask[py][px] != 0) {
                    containsIris = true;
                }
            }

            const char32_t glyph = static_cast<char32_t>(0x2800 + brailleBits);
            if (format == OutputFormat::Pango) {
                if (containsIris && !pangoSpanOpen) {
                    output += "<span foreground=\"";
                    output += irisColor.hex;
                    output += "\">";
                    pangoSpanOpen = true;
                } else if (!containsIris && pangoSpanOpen) {
                    output += "</span>";
                    pangoSpanOpen = false;
                }
                appendUtf8(output, glyph);
            } else if (containsIris && ansiColor) {
                output += "\033[38;2;";
                output += std::to_string(irisColor.red);
                output += ";";
                output += std::to_string(irisColor.green);
                output += ";";
                output += std::to_string(irisColor.blue);
                output += "m";
                appendUtf8(output, glyph);
                output += "\033[0m";
            } else {
                appendUtf8(output, glyph);
            }
        }
        if (pangoSpanOpen) {
            output += "</span>";
        }
        output.push_back('\n');
    }
    return output;
}

std::string makeEyeFrame(int x, int y, OutputFormat format,
                         const RgbColor& irisColor, bool ansiColor) {
    // Keep the original artwork exactly. The two iris patterns are the existing
    // Braille pairs ⠛⠃ (left) and ⠿⠃ (right), not newly drawn replacement dots.
    std::array<std::u32string, 7> art = {
        U"⠀⠀⣀⠠⣄⡀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀",
        U"⠀⠀⠈⠉⠙⠛⠿⠶⠶⣖⣢⣔⣶⡄⠀⠀⠀⠀⠀⢤⣀⣀⣀⣀⣀⣠⣤⣴⣶⡲⠆⠀⠀⠀",
        U"⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠉⠉⠉⠉⠉⠉⠀⠀⠀⠀⠀⠀⠀⠀",
        U"⢀⣀⣤⣤⡖⠛⣭⡉⠓⣦⡀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⣠⢴⠒⠒⠒⠦⢄⡀⠀⠀",
        U"⠙⣇⠀⠀⣷⡀⠛⠃⢀⡇⠙⢦⠀⠀⠀⠀⠀⠀⠀⠀⠀⢀⡿⠟⠉⢿⠀⠿⠃⢀⡇⠈⣱⣦",
        U"⠀⠈⠳⣄⠀⠙⠓⠋⠉⣀⡔⠋⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠻⣦⡀⠘⠷⠦⠶⠋⢀⡴⠋⠀",
        U"⠀⠀⠀⠈⠓⠦⠤⠖⠚⠁⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠙⠷⣦⣤⣶⠞⠉⠀⠀⠀"
    };

    std::size_t characterWidth = 0;
    DotMap pixels = decodeBrailleArt(art, characterWidth);
    DotMap irisMask(pixels.size(),
                    std::vector<std::uint8_t>(pixels.front().size(), 0));

    IrisPattern leftIris = extractIris(pixels, kLeftIrisSourceColumn);
    IrisPattern rightIris = extractIris(pixels, kRightIrisSourceColumn);

    // Remove only the original iris dots before finding new positions. The
    // remaining pixels are the fixed eyelids and surrounding artwork.
    eraseIris(pixels, leftIris);
    eraseIris(pixels, rightIris);

    const int clampedX = std::clamp(x, 0, kCoordinateMax);
    const int clampedY = std::clamp(y, 0, kCoordinateMax);
    const double normalizedX = (static_cast<double>(clampedX) - 749.5) / 749.5;
    const double normalizedY = (static_cast<double>(clampedY) - 749.5) / 749.5;

    const int desiredDx = static_cast<int>(
        std::lround(normalizedX * kMaxIrisHorizontalShift));
    const int desiredDy = static_cast<int>(
        std::lround(normalizedY * kMaxIrisVerticalShift));

    // These boxes keep each original iris inside its own eye. Candidate
    // positions are accepted only when their Braille dots do not cover the
    // fixed eye outline.
    constexpr EyeBounds leftEyeBounds{9, 13, 19, 23};
    constexpr EyeBounds rightEyeBounds{51, 13, 61, 23};

    const auto leftPosition = findIrisPosition(
        pixels, leftIris, desiredDx, desiredDy, leftEyeBounds);
    const auto rightPosition = findIrisPosition(
        pixels, rightIris, desiredDx, desiredDy, rightEyeBounds);

    placeIris(pixels, irisMask, leftIris, leftPosition.first, leftPosition.second);
    placeIris(pixels, irisMask, rightIris, rightPosition.first, rightPosition.second);

    return encodeBrailleArt(pixels, irisMask, format, irisColor, ansiColor);
}

void printFrame(const std::string& frame, bool terminal, bool& firstFrame) {
    if (terminal) {
        // Clear and redraw only for a real terminal. Never send escape sequences
        // to programs consuming this command through a pipe or command substitution.
        std::cout << "\033[2J\033[H";
    } else if (!firstFrame) {
        // Delimit successive plain-text frames for downstream readers.
        std::cout << '\n';
    }
    std::cout << frame << std::flush;
    firstFrame = false;
}


bool parseArgs(int argc, char** argv, Config& config) {
    if (argc < 2) return false;
    const std::string format = argv[1];
    if (format == "ascii") config.outputFormat = OutputFormat::Ascii;
    else if (format == "pango") config.outputFormat = OutputFormat::Pango;
    else return false;

    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") return false;
        if (arg == "--color-file" && i + 1 < argc) {
            config.colorFile = argv[++i];
            config.colorFileProvided = true;
        } else if (arg == "--random" && i + 1 < argc) {
            if (!parseInt(argv[++i], config.randomIntervalMs) ||
                config.randomIntervalMs < 1 || config.randomIntervalMs > 60000) {
                std::cerr << "--random interval must be between 1 and 60000 ms.\n";
                return false;
            }
            config.randomMode = true;
        } else if (arg == "--random-once") {
            config.randomOnceMode = true;
        } else if (arg == "--point" && i + 2 < argc) {
            if (!parseInt(argv[++i], config.fixedX) ||
                !parseInt(argv[++i], config.fixedY) ||
                config.fixedX < 0 || config.fixedX > kCoordinateMax ||
                config.fixedY < 0 || config.fixedY > kCoordinateMax) {
                std::cerr << "--point requires X and Y values from 0 to 1499.\n";
                return false;
            }
            config.pointProvided = true;
        } else if (arg == "--interval-ms" && i + 1 < argc) {
            if (!parseInt(argv[++i], config.intervalMs) ||
                config.intervalMs < 30 || config.intervalMs > 60000) {
                std::cerr << "--interval-ms must be between 30 and 60000 ms.\n";
                return false;
            }
        } else if (arg == "--once") {
            config.once = true;
        } else if (arg == "--no-color") {
            config.noColor = true;
        } else {
            // Any other option belongs to camera mode and should be dispatched
            // to eye_tracker-camera, not silently ignored by the fast renderer.
            std::cerr << "Unsupported option in fast mode: " << arg << "\n";
            return false;
        }
    }

    const int modeCount = static_cast<int>(config.randomMode) +
                          static_cast<int>(config.randomOnceMode) +
                          static_cast<int>(config.pointProvided);
    if (modeCount != 1) {
        std::cerr << "Select exactly one of --random MS, --random-once, or --point X Y.\n";
        return false;
    }
    if (config.once && !config.pointProvided) {
        std::cerr << "--once is only used with --point in fast mode.\n";
        return false;
    }
    return true;
}

std::uint32_t fastSeed() {
    const auto ticks = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    return static_cast<std::uint32_t>(ticks ^ (ticks >> 32) ^
                                      (static_cast<std::uint64_t>(::getpid()) << 16));
}

} // namespace

bool hasOption(int argc, char** argv, const std::string& option) {
    for (int i = 2; i < argc; ++i) {
        if (argv[i] == option) return true;
    }
    return false;
}

bool launchCameraBackend(int argc, char** argv) {
    char executablePath[4096] = {};
    const ssize_t length = ::readlink("/proc/self/exe", executablePath,
                                     sizeof(executablePath) - 1);
    if (length <= 0) {
        std::cerr << "Could not resolve the eye_tracker executable path.\n";
        return false;
    }

    const std::string executable(executablePath, static_cast<std::size_t>(length));
    const auto slash = executable.find_last_of('/');
    const std::string backend = (slash == std::string::npos)
        ? "eye_tracker-camera"
        : executable.substr(0, slash + 1) + "eye_tracker-camera";

    std::vector<char*> arguments;
    arguments.reserve(static_cast<std::size_t>(argc) + 1);
    arguments.push_back(const_cast<char*>(backend.c_str()));
    for (int i = 1; i < argc; ++i) arguments.push_back(argv[i]);
    arguments.push_back(nullptr);

    ::execv(backend.c_str(), arguments.data());
    std::cerr << "Could not start camera backend: " << backend << "\n"
              << "Build it with 'make camera'. The fast random and point modes "
                 "do not need this backend.\n";
    return false;
}

int main(int argc, char** argv) {
    if (argc < 2 || (std::string(argv[1]) != "ascii" &&
                     std::string(argv[1]) != "pango")) {
        printUsage(argv[0]);
        return 1;
    }

    if (hasOption(argc, argv, "--help") || hasOption(argc, argv, "-h")) {
        printUsage(argv[0]);
        return 0;
    }

    // Decide before any OpenCV executable is started. This binary has no
    // OpenCV dependency; camera code runs in a separate process only when
    // no fast, local rendering mode was requested.
    const bool fastMode = hasOption(argc, argv, "--random") ||
                          hasOption(argc, argv, "--random-once") ||
                          hasOption(argc, argv, "--point");
    if (!fastMode) return launchCameraBackend(argc, argv) ? 0 : 3;

    Config config;
    if (!parseArgs(argc, argv, config)) {
        printUsage(argv[0]);
        return 1;
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    RgbColor irisColor;
    if (!loadColorConfig(config, irisColor)) return 2;

    const bool terminal = ::isatty(STDOUT_FILENO) == 1;
    const bool ansiColor = config.outputFormat == OutputFormat::Ascii &&
                           terminal && !config.noColor;
    const bool clearTerminal = config.outputFormat == OutputFormat::Ascii && terminal;
    bool firstFrame = true;

    std::mt19937 randomEngine(fastSeed());
    std::uniform_int_distribution<int> coordinate(0, kCoordinateMax);
    int x = config.fixedX;
    int y = config.fixedY;

    if (config.randomOnceMode) {
        x = coordinate(randomEngine);
        y = coordinate(randomEngine);
        std::cout << makeEyeFrame(x, y, config.outputFormat, irisColor, ansiColor);
        return 0;
    }

    const bool randomMode = config.randomMode;
    const auto interval = std::chrono::milliseconds(
        randomMode ? config.randomIntervalMs : config.intervalMs);
    auto nextFrame = std::chrono::steady_clock::now();

    while (gRunning) {
        if (randomMode) {
            x = coordinate(randomEngine);
            y = coordinate(randomEngine);
        }

        printFrame(makeEyeFrame(x, y, config.outputFormat, irisColor, ansiColor),
                   clearTerminal, firstFrame);

        if (config.once) break;
        nextFrame += interval;
        const auto now = std::chrono::steady_clock::now();
        if (nextFrame < now) nextFrame = now + interval;
        std::this_thread::sleep_until(nextFrame);
    }

    if (ansiColor) std::cout << "\033[0m" << std::flush;
    return 0;
}
