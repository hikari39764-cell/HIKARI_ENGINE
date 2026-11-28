#ifndef HIKARI_SHADER_CONTEXT_HLSLI
#define HIKARI_SHADER_CONTEXT_HLSLI

// 公开着色层（HIKARI/…）：引擎の外（項目・模块）の着色器が include してよいのはこの目录の头だけ。
//
// 「入口の头」はそれぞれ一つの束縛の文脈（どの寄存器を引擎の誰が埋めるか）に属し、一回の編訳で使える文脈は一つ。
// 入口の头は HIKARI_SHADER_CONTEXT を自分の番号に定め、別の番号が既に定まっていれば編訳を止める。
//   PostEffect.hlsli  項目の後処理（.hposteffect）
//   Fullscreen.hlsli  項目の全画面通路（RenderPass）
//   Dispatch.hlsli    項目の計算通路（RenderDispatch）
//   Sprite.hlsli      項目の精灵の材質
//   Playground.hlsli  着色器の試験場
//   Surface.hlsli     模块の面（RenderSurface）。Lighting / Sky / RayScene / Water.hlsli はこの文脈の上に乗る
//   ShadingClass.hlsli 模块の着色の類（引擎の前向き不透明の PS に類の光の応答を差し込む。ShadingClassForward.hlsli で閉じる）
// 文脈を持たない头（ShaderLib.hlsli：引数だけで計算する関数）はどの文脈とも一緒に使える。
//
// 引擎の外の原文が使ってよい名前は、この目录の头で宣言された名前と、この目录の头が行末に「// HIKARI_PUBLIC」を
// 付けて include した内部の头（転出）で宣言された名前だけ。それ以外の内部の名前（公开の头が実装のために読み込んだ
// 头の大域・関数・型・宏）を直接使うと、編訳の前の核对で断られる（Gfx の HIKARI_ShaderIncludePlan）。
#define HIKARI_SHADER_CONTEXT_POST_EFFECT 1
#define HIKARI_SHADER_CONTEXT_FULLSCREEN 2
#define HIKARI_SHADER_CONTEXT_DISPATCH 3
#define HIKARI_SHADER_CONTEXT_SPRITE 4
#define HIKARI_SHADER_CONTEXT_PLAYGROUND 5
#define HIKARI_SHADER_CONTEXT_SURFACE 6
#define HIKARI_SHADER_CONTEXT_SHADING_CLASS 7

#endif
