#include <Windows.h>

// D3D12 Agility SDK の指定。実行ファイルがこの 2 つを公開していると、d3d12.dll は OS 内蔵の実行時の代わりに実行ファイル
// 横の D3D12/ にある D3D12Core.dll（ThirdParty/D3D12AgilitySDK、cmake の hikari_deploy_d3d12_agility_runtime が置く）を
// 読む。d3d12.dll は実行ファイルの公開記号しか見ないので、この翻訳単位は D3D12 デバイスを作る実行ファイルにだけ入れる。
extern "C" {
__declspec(dllexport) extern const UINT D3D12SDKVersion = HIKARI_D3D12_AGILITY_SDK_VERSION;
__declspec(dllexport) extern const char* D3D12SDKPath = ".\\D3D12\\";
}
