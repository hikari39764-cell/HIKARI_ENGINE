#ifndef HIKARI_SURFACE_PARTITION_INCLUDED
#define HIKARI_SURFACE_PARTITION_INCLUDED

// 水面の着色経路を持つかの compile-time 分割。PS は担当外の着色経路を持たずに済む。
//   ALL     : 全経路 (水面・一般面)。depth-aware/transparent の pass と診断表示用。
//   GENERAL : 水面を除く一般面（不透明 Forward）。
#define HIKARI_SURFACE_PARTITION_ALL 0
#define HIKARI_SURFACE_PARTITION_GENERAL 1

#ifndef HIKARI_SURFACE_PARTITION
#define HIKARI_SURFACE_PARTITION HIKARI_SURFACE_PARTITION_ALL
#endif

// 材質の種類による compile-time 分割。標準 PBR（program 0）の面は式の解釈と風格化の経路を持たない PS で描き、
// 大きな PS の register 圧で標準の面まで遅くならないようにする。AS は面の flag で振り分ける。
//   ANY      : 分割しない。
//   STANDARD : 標準 PBR の材質だけ。
//   PROGRAM  : 材質 program（式・風格化）を持つ材質だけ（模块の着色の類を除く）。
//   MODULE   : 模块の着色の類の材質だけ（HIKARI/ShadingClass.hlsli で書いた類の応答で描く）。
#define HIKARI_MATERIAL_CLASS_ANY 0
#define HIKARI_MATERIAL_CLASS_STANDARD 1
#define HIKARI_MATERIAL_CLASS_PROGRAM 2
#define HIKARI_MATERIAL_CLASS_MODULE 3

#ifndef HIKARI_MATERIAL_CLASS
#define HIKARI_MATERIAL_CLASS HIKARI_MATERIAL_CLASS_ANY
#endif

// 間接拡散光の出どころによる compile-time 分割。光照贴图の面（実例に光照贴图があれば全面が光照贴图）は探針を読む
// 命令を持たない PS で描く（読まない分岐でも命令があるだけで register を占め、前向きが 4 割遅かった）。
// AS は面の flag（HIKARI_SURFACE_GPU_SCENE_FLAG_LIGHTMAPPED）で振り分ける。
//   ANY      : 分割しない。
//   PROBES   : 光照贴图の無い面だけ（PS は ANY と同じ）。
//   LIGHTMAP : 光照贴图の面だけ。
//   MASS     : 標準材質の大量配置の面だけ。探針は mesh shader が meshlet ごとに読み、PS は読まない（森の視点で前向きの
//              約 3 割が探針の読み出しだった）。標準材質の PROBES はこの面を描かない。
//   VERTEX   : 環境の拡散光を頂点ごとに読む材質の面だけ（光照贴图の面を除く。角色卡通の類）。環境の拡散光は
//              mesh shader が頂点ごとに読み、PS は探針の命令を持たない（画素ごとに 7 回読み、脸部特写の前向きの 6 割
//              だった）。同じ材質の類の PROBES はこの面を描かない。AS は面の flag（HIKARI_SURFACE_GPU_SCENE_FLAG_VERTEX_GI）
//              で振り分ける。
#define HIKARI_SURFACE_LIGHTING_ANY 0
#define HIKARI_SURFACE_LIGHTING_PROBES 1
#define HIKARI_SURFACE_LIGHTING_LIGHTMAP 2
#define HIKARI_SURFACE_LIGHTING_MASS 3
#define HIKARI_SURFACE_LIGHTING_VERTEX 4

#ifndef HIKARI_SURFACE_LIGHTING
#define HIKARI_SURFACE_LIGHTING HIKARI_SURFACE_LIGHTING_ANY
#endif

// 深度を書く pass（GeometryAux）の被覆による compile-time 分割。PS が画素を捨てうると提前深度が効かず、隠れた面まで
// 着色する。alpha test・材質の特効・材質 program（式の被覆、殻）を持たない面は捨てない PS で先に描き、捨てうる面は後で
// 描いて先の深度で隠れた画素を着色の前に落とす。AS は面の flag で振り分ける。
//   ANY    : 分割しない。
//   OPAQUE : 捨てない面だけ。
//   CLIP   : 捨てうる面だけ。
#define HIKARI_SURFACE_COVERAGE_ANY 0
#define HIKARI_SURFACE_COVERAGE_OPAQUE 1
#define HIKARI_SURFACE_COVERAGE_CLIP 2

#ifndef HIKARI_SURFACE_COVERAGE
#define HIKARI_SURFACE_COVERAGE HIKARI_SURFACE_COVERAGE_ANY
#endif

#endif
