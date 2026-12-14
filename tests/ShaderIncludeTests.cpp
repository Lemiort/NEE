#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

#include "Shader.hpp"

namespace {
// Counts the non-overlapping occurrences of needle in haystack.
std::size_t CountOccurrences(const std::string& haystack,
                             const std::string& needle) {
    std::size_t count = 0;
    for (std::size_t position = haystack.find(needle);
         position != std::string::npos;
         position = haystack.find(needle, position + 1)) {
        ++count;
    }
    return count;
}
}  // namespace

// Every test gets a fresh directory below the system temporary directory,
// named after the test, so tests never share files.
class ShaderIncludes : public ::testing::Test {
protected:
    void SetUp() override {
        const std::string testName =
            ::testing::UnitTest::GetInstance()->current_test_info()->name();
        directory_ = std::filesystem::temp_directory_path() /
                     ("nee-shader-includes-" + testName);
        std::filesystem::remove_all(directory_);
        std::filesystem::create_directories(directory_);
    }

    void TearDown() override { std::filesystem::remove_all(directory_); }

    // Writes text to a file below the fixture directory, creating any
    // missing subdirectories.
    void Write(const std::string& name, const std::string& text) {
        const std::filesystem::path path = directory_ / name;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::out | std::ios::binary);
        output << text;
    }

    std::filesystem::path directory_;
};

TEST_F(ShaderIncludes, SourcesWithoutIncludesAreUnchanged) {
    const std::string source = "#version 460 core\nvoid main() {}\n";
    EXPECT_EQ(ExpandShaderIncludes(source, directory_), source);
}

TEST_F(ShaderIncludes, IncludesAreReplacedByTheFile) {
    Write("common.glsl", "float Half(float x) { return x * 0.5; }\n");
    const std::string expanded = ExpandShaderIncludes(
        "#version 460 core\n#include \"common.glsl\"\nvoid main() {}\n",
        directory_);
    EXPECT_NE(expanded.find("float Half"), std::string::npos);
    EXPECT_EQ(expanded.find("#include"), std::string::npos);
    EXPECT_NE(expanded.find("#line 1 1\n"), std::string::npos);
    EXPECT_NE(expanded.find("#line 3 0\n"), std::string::npos);
    EXPECT_TRUE(expanded.starts_with("#version 460 core\n"));
}

TEST_F(ShaderIncludes, NestedIncludesResolveFromTheirOwnFolder) {
    Write("lib/a.glsl", "#include \"b.glsl\"\n");
    Write("lib/b.glsl", "float B;\n");
    const std::string expanded =
        ExpandShaderIncludes("#include \"lib/a.glsl\"\n", directory_);
    EXPECT_NE(expanded.find("float B;"), std::string::npos);
}

TEST_F(ShaderIncludes, EachFileIsIncludedOnce) {
    Write("common.glsl", "float Half(float x) { return x * 0.5; }\n");
    const std::string expanded = ExpandShaderIncludes(
        "#include \"common.glsl\"\n#include \"common.glsl\"\n", directory_);
    EXPECT_EQ(CountOccurrences(expanded, "float Half"), 1U);
}

TEST_F(ShaderIncludes, CyclesEnd) {
    Write("a.glsl", "// marker A\n#include \"b.glsl\"\n");
    Write("b.glsl", "// marker B\n#include \"a.glsl\"\n");
    const std::string expanded =
        ExpandShaderIncludes("#include \"a.glsl\"\n", directory_);
    EXPECT_EQ(CountOccurrences(expanded, "// marker A"), 1U);
    EXPECT_EQ(CountOccurrences(expanded, "// marker B"), 1U);
}

TEST_F(ShaderIncludes, CrlfLinesAreRecognized) {
    Write("common.glsl", "float Half(float x) { return x * 0.5; }\n");
    const std::string expanded = ExpandShaderIncludes(
        "#version 460 core\r\n#include \"common.glsl\"\r\n", directory_);
    EXPECT_NE(expanded.find("float Half"), std::string::npos);
}

TEST_F(ShaderIncludes, MissingIncludesThrow) {
    EXPECT_THROW(
        ExpandShaderIncludes("#include \"missing.glsl\"\n", directory_),
        std::runtime_error);
}

TEST_F(ShaderIncludes, ReadShaderSourceExpandsRelativeToTheFile) {
    Write("shaders/main.fsh", "#include \"common.glsl\"\n");
    Write("shaders/common.glsl", "float Half(float x) { return x * 0.5; }\n");
    const std::string expanded =
        ReadShaderSource(directory_ / "shaders/main.fsh");
    EXPECT_NE(expanded.find("float Half"), std::string::npos);
}
