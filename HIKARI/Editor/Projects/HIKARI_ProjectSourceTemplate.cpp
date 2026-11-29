#include "Editor/Projects/HIKARI_ProjectSourceTemplate.h"

namespace HIKARI::EDITOR::PROJECT_TEMPLATE {

std::string MakeProjectCppIdentifier(std::string_view name) {
    std::string identifier{};
    identifier.reserve(name.size() + 8u);
    bool previousUnderscore = false;
    for (const unsigned char character : name) {
        const bool alphaNumeric = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                                  (character >= '0' && character <= '9');
        if (alphaNumeric) {
            identifier.push_back(static_cast<char>(character));
            previousUnderscore = false;
        } else if (!previousUnderscore && !identifier.empty()) {
            identifier.push_back('_');
            previousUnderscore = true;
        }
    }
    while (!identifier.empty() && identifier.back() == '_') {
        identifier.pop_back();
    }
    if (identifier.empty()) {
        identifier = "Game";
    }
    // C++ キーワードや予約識別子をプロジェクト名から生成しない。
    return "Project_" + identifier;
}

std::string MakeGameProjectCMake(const std::string& identifier) {
    return "cmake_minimum_required(VERSION 3.28)\n\n"
           "project(" +
           identifier +
           " LANGUAGES CXX)\n\n"
           "if(NOT WIN32 OR NOT MSVC OR "
           "NOT CMAKE_SIZEOF_VOID_P EQUAL 8)\n"
           "    message(FATAL_ERROR\n"
           "        \"HIKARI GameProjects require x64 "
           "Visual Studio 2022.\")\n"
           "endif()\n\n"
           "find_package(HIKARI CONFIG REQUIRED)\n\n"
           "hikari_add_game_project(\n"
           "    NAME \"" +
           identifier +
           "\"\n"
           "    SOURCE_DIR Source/Runtime)\n";
}

std::string MakeGameProjectModule(const std::string& identifier) {
    return R"cpp(// ゲームはこのヘッダー一つで書く（部品・システム・イベント・サービス。使い方は HIKARI/Game.h の頭）。
#include "HIKARI/Game.h"

namespace )cpp" +
           identifier + R"cpp( {

// 部品：物体に付けて、自分のデータ（FIELD）と振る舞いを持つ。FIELD は検査器と場面の保存の両方に出る。
struct Spinner : HIKARI::Component {
    HIKARI_COMPONENT(Spinner, "回転")
    FIELD(float, degreesPerSecond, 90.0f, "毎秒の角度", HIKARI::Range(-720, 720))

    void Update(float dt) override {
        const HIKARI::Quat turn = HIKARI::Quat::Yaw(degreesPerSecond * HIKARI::kDegToRad * dt);
        Self().SetRotation(turn * Self().Rotation());
    }
};

// システム：多くの物体にまたがる規則（一つの世界に一つ）。HIKARI_USES(Spinner) と書けば、場面に Spinner がある時だけ使う。
struct PlayClock : HIKARI::System {
    HIKARI_SYSTEM(PlayClock)

    void OnStart() override { elapsed = 0.0f; }
    void PostUpdate(float dt) override {
        elapsed += dt;
        HIKARI::Params::Set("Game.Elapsed", elapsed); // UI の型紙・演出が "Game.Elapsed" で読める
    }

    float elapsed = 0.0f;
};

} // namespace )cpp" +
           identifier + R"cpp(

// モジュールの入口（DLL に一つ、名前空間の外）。部品の型名は ")cpp" +
           identifier + R"cpp(.Spinner"、機能 ")cpp" + identifier +
           R"cpp(.Game" は自動で有効。
HIKARI_GAME(")cpp" +
           identifier + R"cpp(")
)cpp";
}

std::string MakeProjectGitAttributes() {
    return "* text=auto\n\n"
           "Assets/**/*.bin filter=lfs diff=lfs merge=lfs -text\n"
           "Assets/**/*.dds filter=lfs diff=lfs merge=lfs -text\n"
           "Assets/**/*.png filter=lfs diff=lfs merge=lfs -text\n";
}

} // namespace HIKARI::EDITOR::PROJECT_TEMPLATE
