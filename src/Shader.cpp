#include "Shader.hpp"

#include <glad/gl.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iomanip>
#include <limits>
#include <ranges>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "spdlog/spdlog.h"

struct ShaderCacheManifest {
    std::uint32_t cacheVersion{};
    std::string vendor;
    std::string renderer;
    std::string driverVersion;

    bool operator==(const ShaderCacheManifest&) const = default;
};

namespace {
constexpr std::array<char, 8> kCacheMagic{'N', 'E', 'E', 'G',
                                          'L', 'B', 'I', 'N'};
constexpr std::uint32_t kCacheVersion = 1;
constexpr std::uintmax_t kMaximumCacheSize = 64ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;
const std::filesystem::path kCacheDirectory{"shader-cache"};
const std::filesystem::path kCacheManifest = kCacheDirectory / "manifest.json";

void HashBytes(std::uint64_t& hash, std::string_view bytes) {
    for (const unsigned char byte : bytes) {
        hash ^= byte;
        hash *= kFnvPrime;
    }
}

template <typename Value>
bool ReadValue(std::ifstream& input, Value& value) {
    return static_cast<bool>(
        input.read(reinterpret_cast<char*>(&value), sizeof(value)));
}

template <typename Value>
void WriteValue(std::ofstream& output, const Value& value) {
    output.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

std::string_view GlString(GLenum name) {
    const GLubyte* value = glGetString(name);
    return value == nullptr
               ? std::string_view{}
               : std::string_view{reinterpret_cast<const char*>(value)};
}

std::uint64_t ShaderFingerprint(std::string_view vertex,
                                std::string_view geometry,
                                std::string_view fragment,
                                std::string_view compute) {
    std::uint64_t hash = kFnvOffset;
    HashBytes(hash, "vertex\0");
    HashBytes(hash, vertex);
    HashBytes(hash, "geometry\0");
    HashBytes(hash, geometry);
    HashBytes(hash, "fragment\0");
    HashBytes(hash, fragment);
    HashBytes(hash, "compute\0");
    HashBytes(hash, compute);
    HashBytes(hash, GlString(GL_VENDOR));
    HashBytes(hash, GlString(GL_RENDERER));
    HashBytes(hash, GlString(GL_VERSION));
    return hash;
}

ShaderCacheManifest CurrentCacheManifest() {
    return {.cacheVersion = kCacheVersion,
            .vendor = std::string{GlString(GL_VENDOR)},
            .renderer = std::string{GlString(GL_RENDERER)},
            .driverVersion = std::string{GlString(GL_VERSION)}};
}

std::filesystem::path CachePath(std::uint64_t fingerprint) {
    std::ostringstream filename;
    filename << std::hex << std::setfill('0') << std::setw(16) << fingerprint
             << ".bin";
    return kCacheDirectory / filename.str();
}

void RemoveCacheFile(const std::filesystem::path& path) {
    std::error_code error;
    std::filesystem::remove(path, error);
    if (error) {
        spdlog::warn("Cannot remove shader cache file '{}': {}", path.string(),
                     error.message());
    }
}

void ClearCacheFiles() {
    std::error_code error;
    if (!std::filesystem::exists(kCacheDirectory, error)) {
        return;
    }
    for (std::filesystem::directory_iterator entry{kCacheDirectory, error}, end;
         entry != end && !error; entry.increment(error)) {
        if (entry->is_regular_file(error)) {
            RemoveCacheFile(entry->path());
        }
    }
    if (error) {
        spdlog::warn("Cannot completely inspect shader cache '{}': {}",
                     kCacheDirectory.string(), error.message());
    }
}

void EnsureCacheIsCurrent() {
    static const bool checked = [] {
        const ShaderCacheManifest current = CurrentCacheManifest();
        ShaderCacheManifest stored;
        const auto readError =
            glz::read_file_json(stored, kCacheManifest.string(), std::string{});
        if (!readError && stored == current) {
            return true;
        }

        ClearCacheFiles();
        std::error_code error;
        std::filesystem::create_directories(kCacheDirectory, error);
        if (error) {
            spdlog::warn("Cannot create shader cache directory: {}",
                         error.message());
            return true;
        }
        const auto writeError = glz::write_file_json(
            current, kCacheManifest.string(), std::string{});
        if (!writeError) {
            spdlog::info("Shader cache invalidated for current GPU/driver");
        } else {
            spdlog::warn("Cannot write shader cache manifest '{}': {}",
                         kCacheManifest.string(),
                         glz::format_error(writeError));
        }
        return true;
    }();
    (void)checked;
}

void PruneShaderCache() {
    struct CacheFile {
        std::filesystem::path path;
        std::filesystem::file_time_type modified;
        std::uintmax_t size;
    };

    std::vector<CacheFile> files;
    std::uintmax_t totalSize = 0;
    std::error_code error;
    for (std::filesystem::directory_iterator entry{kCacheDirectory, error}, end;
         entry != end && !error; entry.increment(error)) {
        if (!entry->is_regular_file(error) || error ||
            entry->path().extension() != ".bin" ||
            entry->path() == kCacheManifest) {
            continue;
        }
        const auto size = entry->file_size(error);
        if (error) break;
        const auto modified = entry->last_write_time(error);
        if (error) break;
        files.push_back({entry->path(), modified, size});
        totalSize += size;
    }
    if (error || totalSize <= kMaximumCacheSize) {
        return;
    }

    std::ranges::sort(files, {}, &CacheFile::modified);
    for (const auto& file : files) {
        if (totalSize <= kMaximumCacheSize) break;
        RemoveCacheFile(file.path);
        totalSize -= file.size;
    }
}

bool SupportsProgramBinaries() {
    if (glGetProgramBinary == nullptr || glProgramBinary == nullptr ||
        glProgramParameteri == nullptr) {
        return false;
    }
    GLint formatCount = 0;
    glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formatCount);
    return formatCount > 0;
}

GLuint CompileShader(std::string_view source, GLenum type) {
    const GLuint shader = glCreateShader(type);
    if (shader == 0) {
        throw std::runtime_error("Unable to create shader");
    }

    const char* sourceData = source.data();
    const auto sourceLength = static_cast<GLint>(source.size());
    glShaderSource(shader, 1, &sourceData, &sourceLength);
    glCompileShader(shader);

    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_TRUE) {
        return shader;
    }

    GLint logLength = 0;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &logLength);
    std::vector<GLchar> errorLog(
        static_cast<std::size_t>(logLength > 0 ? logLength : 1));
    glGetShaderInfoLog(shader, logLength, nullptr, errorLog.data());
    spdlog::error("Error compiling shader: '{}'", errorLog.data());
    glDeleteShader(shader);
    throw std::runtime_error("Error compiling shader");
}

// Matches one #include "name" line: optional spaces or tabs, '#', optional
// spaces or tabs, the word include, at least one space or tab, a
// double-quoted name and then only optional spaces or tabs. The pattern
// itself contains the characters )" that end a plain R"(...)" raw string, so
// the raw string uses a named delimiter.
const std::regex kIncludeLinePattern{
    R"re(^[ \t]*#[ \t]*include[ \t]+"([^"]+)"[ \t]*$)re"};

// Expands every #include line in `source` and returns the result. Included
// files are resolved relative to `directory`; the includes inside an
// included file resolve relative to that file's own directory. `included`
// holds the canonical path of every file expanded so far, so each file is
// expanded at most once per source and cycles end; `nextSourceNumber` is the
// #line source string number handed to the next file included for the first
// time. `sourceNumber` is the number of the file being expanded, named by
// the #line directive that returns to it after an included file. A file
// that cannot be read makes ReadFile throw std::runtime_error, which
// propagates to the caller.
std::string ExpandSourceIncludes(std::string_view source,
                                 const std::filesystem::path& directory,
                                 std::vector<std::filesystem::path>& included,
                                 int& nextSourceNumber, int sourceNumber) {
    std::string result;
    std::size_t position = 0;
    int lineNumber = 0;
    while (position < source.size()) {
        const std::size_t newlinePosition = source.find('\n', position);
        const bool hasNewline = newlinePosition != std::string_view::npos;
        std::string_view line = source.substr(
            position,
            (hasNewline ? newlinePosition : source.size()) - position);
        position = hasNewline ? newlinePosition + 1 : source.size();
        ++lineNumber;

        // Strip one trailing carriage return so include lines in files with
        // CRLF endings are still recognized; unchanged lines are copied
        // byte for byte and every replaced line ends with '\n'.
        std::string_view content = line;
        if (!content.empty() && content.back() == '\r') {
            content.remove_suffix(1);
        }

        std::match_results<std::string_view::const_iterator> match;
        if (!std::regex_match(content.begin(), content.end(), match,
                              kIncludeLinePattern)) {
            result.append(line);
            if (hasNewline) {
                result.push_back('\n');
            }
            continue;
        }

        const std::filesystem::path candidate =
            std::filesystem::weakly_canonical(directory / match[1].str());
        if (std::ranges::find(included, candidate) != included.end()) {
            // The file was included earlier; an empty line keeps the
            // surrounding line numbers.
            if (hasNewline) {
                result.push_back('\n');
            }
            continue;
        }

        included.push_back(candidate);
        const int includeNumber = nextSourceNumber++;
        std::string expanded =
            ExpandSourceIncludes(ReadFile(candidate), candidate.parent_path(),
                                 included, nextSourceNumber, includeNumber);
        if (expanded.empty() || expanded.back() != '\n') {
            expanded.push_back('\n');
        }
        result += "#line 1 " + std::to_string(includeNumber) + "\n";
        result += expanded;
        // Return to the including file at the line after the include line.
        result += "#line " + std::to_string(lineNumber + 1) + " " +
                  std::to_string(sourceNumber) + "\n";
    }
    return result;
}

}  // namespace

std::string ReadFile(const std::filesystem::path& filepath) {
    std::ifstream file(filepath, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        spdlog::error("Failed to open file: {}", filepath.string());
        throw std::runtime_error("Failed to open file: " + filepath.string());
    }

    const auto fileSize = std::filesystem::file_size(filepath);
    std::string content;
    if (fileSize > static_cast<std::uintmax_t>(content.max_size()) ||
        fileSize > static_cast<std::uintmax_t>(
                       std::numeric_limits<std::streamsize>::max())) {
        throw std::length_error("File is too large to read: " +
                                filepath.string());
    }
    content.resize(static_cast<std::size_t>(fileSize));
    file.read(content.data(), static_cast<std::streamsize>(fileSize));
    if (!file) {
        throw std::runtime_error("Failed to read file: " + filepath.string());
    }
    return content;
}

std::string ExpandShaderIncludes(std::string_view source,
                                 const std::filesystem::path& directory) {
    std::vector<std::filesystem::path> included;
    int nextSourceNumber = 1;
    return ExpandSourceIncludes(source, directory, included, nextSourceNumber,
                                0);
}

std::string ReadShaderSource(const std::filesystem::path& path) {
    // The file itself is source string 0 and starts out in the included
    // list, so a file that includes itself is a no-op.
    std::vector<std::filesystem::path> included{
        std::filesystem::weakly_canonical(path)};
    int nextSourceNumber = 1;
    return ExpandSourceIncludes(ReadFile(path), path.parent_path(), included,
                                nextSourceNumber, 0);
}

Shader::Shader(MaterialUse materialUse) : materialUse_(materialUse) {}

void Shader::AddShader(const std::string& source, ShaderType type) {
    if (initialized || shaderProgramID != 0) {
        throw std::logic_error("Cannot add a shader after program linking");
    }
    switch (type) {
        case ShaderType::Vertex:
            vertexSource_ = source;
            break;
        case ShaderType::Fragment:
            fragmentSource_ = source;
            break;
        case ShaderType::Geometry:
            geometrySource_ = source;
            break;
        case ShaderType::Compute:
            computeSource_ = source;
            break;
    }
}

bool Shader::TryLoadCachedProgram() {
    if (!SupportsProgramBinaries()) {
        return false;
    }

    EnsureCacheIsCurrent();
    const auto fingerprint = ShaderFingerprint(vertexSource_, geometrySource_,
                                               fragmentSource_, computeSource_);
    const auto path = CachePath(fingerprint);
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }

    std::array<char, kCacheMagic.size()> magic{};
    std::uint32_t version = 0;
    std::uint32_t format = 0;
    std::uint64_t storedFingerprint = 0;
    std::uint64_t binarySize = 0;
    input.read(magic.data(), static_cast<std::streamsize>(magic.size()));
    if (!ReadValue(input, version) || !ReadValue(input, format) ||
        !ReadValue(input, storedFingerprint) || !ReadValue(input, binarySize) ||
        magic != kCacheMagic || version != kCacheVersion ||
        storedFingerprint != fingerprint || binarySize == 0 ||
        binarySize >
            static_cast<std::uint64_t>(std::numeric_limits<GLsizei>::max())) {
        input.close();
        RemoveCacheFile(path);
        return false;
    }

    std::vector<std::byte> binary(static_cast<std::size_t>(binarySize));
    if (!input.read(reinterpret_cast<char*>(binary.data()),
                    static_cast<std::streamsize>(binary.size()))) {
        input.close();
        RemoveCacheFile(path);
        return false;
    }

    shaderProgramID = glCreateProgram();
    glProgramBinary(shaderProgramID, static_cast<GLenum>(format), binary.data(),
                    static_cast<GLsizei>(binary.size()));
    GLint linked = GL_FALSE;
    glGetProgramiv(shaderProgramID, GL_LINK_STATUS, &linked);
    if (linked == GL_TRUE) {
        initialized = true;
        spdlog::debug("Loaded shader program cache '{}'", path.string());
        return true;
    }

    glDeleteProgram(shaderProgramID);
    shaderProgramID = 0;
    RemoveCacheFile(path);
    spdlog::warn("Rejected stale shader program cache '{}'; recompiling",
                 path.string());
    return false;
}

void Shader::CompileAndAttachShaders() {
    if (!vertexSource_.empty()) {
        vShader = CompileShader(vertexSource_, GL_VERTEX_SHADER);
        glAttachShader(shaderProgramID, vShader);
    }
    if (!fragmentSource_.empty()) {
        fShader = CompileShader(fragmentSource_, GL_FRAGMENT_SHADER);
        glAttachShader(shaderProgramID, fShader);
    }
    if (!geometrySource_.empty()) {
        gShader = CompileShader(geometrySource_, GL_GEOMETRY_SHADER);
        glAttachShader(shaderProgramID, gShader);
    }
    if (!computeSource_.empty()) {
        cShader = CompileShader(computeSource_, GL_COMPUTE_SHADER);
        glAttachShader(shaderProgramID, cShader);
    }
}

void Shader::SaveProgramBinary() const {
    if (!SupportsProgramBinaries()) {
        return;
    }

    EnsureCacheIsCurrent();
    GLint binaryLength = 0;
    glGetProgramiv(shaderProgramID, GL_PROGRAM_BINARY_LENGTH, &binaryLength);
    if (binaryLength <= 0) {
        return;
    }

    std::vector<std::byte> binary(static_cast<std::size_t>(binaryLength));
    GLenum format = 0;
    GLsizei written = 0;
    glGetProgramBinary(shaderProgramID, binaryLength, &written, &format,
                       binary.data());
    if (written <= 0) {
        return;
    }

    const auto fingerprint = ShaderFingerprint(vertexSource_, geometrySource_,
                                               fragmentSource_, computeSource_);
    const auto path = CachePath(fingerprint);
    std::error_code directoryError;
    std::filesystem::create_directories(path.parent_path(), directoryError);
    if (directoryError) {
        spdlog::warn("Cannot create shader cache directory: {}",
                     directoryError.message());
        return;
    }

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        spdlog::warn("Cannot write shader program cache '{}'", path.string());
        return;
    }
    output.write(kCacheMagic.data(),
                 static_cast<std::streamsize>(kCacheMagic.size()));
    WriteValue(output, kCacheVersion);
    WriteValue(output, static_cast<std::uint32_t>(format));
    WriteValue(output, fingerprint);
    WriteValue(output, static_cast<std::uint64_t>(written));
    output.write(reinterpret_cast<const char*>(binary.data()), written);
    output.close();
    if (!output) {
        RemoveCacheFile(path);
        spdlog::warn("Failed while writing shader program cache '{}'",
                     path.string());
        return;
    }
    PruneShaderCache();
}

void Shader::Link() {
    if (initialized || TryLoadCachedProgram()) {
        return;
    }

    shaderProgramID = glCreateProgram();
    if (shaderProgramID == 0) {
        throw std::runtime_error("Error creating shader program");
    }
    if (SupportsProgramBinaries()) {
        glProgramParameteri(shaderProgramID, GL_PROGRAM_BINARY_RETRIEVABLE_HINT,
                            GL_TRUE);
    }
    CompileAndAttachShaders();
    glLinkProgram(shaderProgramID);

    GLint success = GL_FALSE;
    glGetProgramiv(shaderProgramID, GL_LINK_STATUS, &success);
    if (success != GL_TRUE) {
        GLint logLength = 0;
        glGetProgramiv(shaderProgramID, GL_INFO_LOG_LENGTH, &logLength);
        std::vector<GLchar> errorLog(
            static_cast<std::size_t>(logLength > 0 ? logLength : 1));
        glGetProgramInfoLog(shaderProgramID, logLength, nullptr,
                            errorLog.data());
        spdlog::error("Error linking shader program: '{}'", errorLog.data());
        throw std::runtime_error("Error linking shader program");
    }

    // Program validation examines current draw state. DSA setup deliberately
    // leaves VAOs and textures unbound, so validate linking here, not draw state.
    initialized = true;
    SaveProgramBinary();
}

void Shader::Use() {
    if (!initialized) {
        Link();
    }
    glUseProgram(shaderProgramID);
}

GLint Shader::GetAttribLocation(const std::string& attribute) const {
    return glGetAttribLocation(shaderProgramID, attribute.c_str());
}

GLint Shader::GetUniformLocation(std::string_view name) const {
    if (const auto known = uniformLocations_.find(name);
        known != uniformLocations_.end()) {
        return known->second;
    }
    const std::string key(name);
    const GLint location = glGetUniformLocation(shaderProgramID, key.c_str());
    // Before linking there is nothing to remember.
    if (initialized) uniformLocations_.emplace(key, location);
    return location;
}

void Shader::SetMaterialVectors(
    std::span<const std::pair<std::string, glm::vec4>> vectors) {
    // Note each new name while its uniform still holds the linked value.
    for (const std::string& name : vectors | std::views::keys) {
        if (std::ranges::find(materialVectors_, name, &MaterialVector::name) !=
            materialVectors_.end()) {
            continue;
        }
        MaterialVector& added = materialVectors_.emplace_back(
            name, GetUniformLocation(name), glm::vec4(0.0F));
        if (added.location >= 0) {
            glGetUniformfv(shaderProgramID, added.location,
                           glm::value_ptr(added.linkedValue));
        }
    }
    for (const auto& [name, location, linkedValue] : materialVectors_) {
        if (location < 0) continue;
        const auto set = std::ranges::find(
            vectors, name, &std::pair<std::string, glm::vec4>::first);
        const glm::vec4& value =
            set != vectors.end() ? set->second : linkedValue;
        glProgramUniform4fv(shaderProgramID, location, 1,
                            glm::value_ptr(value));
    }
}

Shader::~Shader() {
    if (vShader != 0) glDeleteShader(vShader);
    if (fShader != 0) glDeleteShader(fShader);
    if (gShader != 0) glDeleteShader(gShader);
    if (cShader != 0) glDeleteShader(cShader);
    if (shaderProgramID != 0) glDeleteProgram(shaderProgramID);
}
