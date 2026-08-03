// YMM4 (ゆっくりムービーメーカー4) 4.55+ の OpenFX ホスト向けサンプルプラグイン。
//
// 1つのバンドルに3つのプラグインを収録し、YMM4が扱う3つの用途をそれぞれ実装する。
//   Tint       : Filter     コンテキスト -> YMM4の「映像エフェクト」
//   Checker    : Generator  コンテキスト -> YMM4の「図形」「模様」
//   Wipe       : Transition コンテキスト -> YMM4の「場面切り替え」
//
// YMM4がプラグインを「非対応」と判定する条件（本体バイナリのリソース文字列より）と、
// このコードでの対応箇所は describeCommon() のコメントを参照。
//
// OFX Support ライブラリは使わず、C API を直接叩いている。依存はヘッダのみ。

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ofxCore.h"
#include "ofxGPURender.h"
#include "ofxImageEffect.h"
#include "ofxMemory.h"
#include "ofxParam.h"
#include "ofxPixels.h"
#include "ofxProperty.h"

namespace {

const OfxHost* gHost = nullptr;
OfxImageEffectSuiteV1* gEffect = nullptr;
OfxPropertySuiteV1* gProp = nullptr;
OfxParameterSuiteV1* gParam = nullptr;

enum PluginKind { kTint = 0, kChecker = 1, kWipe = 2, kPluginCount = 3 };

// ------------------------------------------------------------------ 診断ログ
//
// 環境変数 YMM4_OFX_SAMPLE_LOG にファイルパスを設定した場合のみ、そこへ追記する。
// 未設定なら何もしない（＝通常利用時はディスクに触らない）。
// ホストが実際に何を渡してきているかを確認するためのもの。

void debugLog(const char* format, ...) {
    static const char* const path = std::getenv("YMM4_OFX_SAMPLE_LOG");
    if (path == nullptr) return;
    FILE* file = std::fopen(path, "a");
    if (file == nullptr) return;
    va_list args;
    va_start(args, format);
    std::vfprintf(file, format, args);
    va_end(args);
    std::fclose(file);
}

// ---------------------------------------------------------------- 画像アクセス

struct Image {
    OfxPropertySetHandle handle = nullptr;
    void* data = nullptr;
    int rowBytes = 0;
    OfxRectI bounds = {0, 0, 0, 0};
};

bool fetchImage(OfxImageClipHandle clip, OfxTime time, Image& out) {
    if (clip == nullptr) return false;
    if (gEffect->clipGetImage(clip, time, nullptr, &out.handle) != kOfxStatOK) return false;
    if (out.handle == nullptr) return false;
    gProp->propGetPointer(out.handle, kOfxImagePropData, 0, &out.data);
    gProp->propGetInt(out.handle, kOfxImagePropRowBytes, 0, &out.rowBytes);
    gProp->propGetIntN(out.handle, kOfxImagePropBounds, 4, &out.bounds.x1);
    return out.data != nullptr;
}

void releaseImage(Image& img) {
    if (img.handle != nullptr) {
        gEffect->clipReleaseImage(img.handle);
        img.handle = nullptr;
    }
}

// RGBA float 前提（describeCommon で float 深度のみを宣言しているため）
inline float* pixelAt(const Image& img, int x, int y) {
    if (x < img.bounds.x1 || x >= img.bounds.x2) return nullptr;
    if (y < img.bounds.y1 || y >= img.bounds.y2) return nullptr;
    char* row = static_cast<char*>(img.data) +
                static_cast<size_t>(y - img.bounds.y1) * static_cast<size_t>(img.rowBytes);
    return reinterpret_cast<float*>(row) + static_cast<size_t>(x - img.bounds.x1) * 4;
}

// ---------------------------------------------------------------- パラメータ取得

// パラメータを取得できなかった場合は fallback を返す。
// 0.0 を返すとホスト側の実装差で「効果が全く効かない」状態になり原因が分かりにくいため、
// 宣言時の既定値をそのまま fallback として渡すこと。
double paramDouble(OfxImageEffectHandle instance, const char* name, OfxTime time,
                   double fallback) {
    OfxParamSetHandle set = nullptr;
    OfxParamHandle handle = nullptr;
    double value = fallback;
    gEffect->getParamSet(instance, &set);
    if (gParam->paramGetHandle(set, name, &handle, nullptr) != kOfxStatOK) return fallback;
    if (gParam->paramGetValueAtTime(handle, time, &value) != kOfxStatOK) return fallback;
    return value;
}

void paramRgb(OfxImageEffectHandle instance, const char* name, OfxTime time, double rgb[3]) {
    OfxParamSetHandle set = nullptr;
    OfxParamHandle handle = nullptr;
    rgb[0] = rgb[1] = rgb[2] = 0.0;
    gEffect->getParamSet(instance, &set);
    if (gParam->paramGetHandle(set, name, &handle, nullptr) != kOfxStatOK) return;
    gParam->paramGetValueAtTime(handle, time, &rgb[0], &rgb[1], &rgb[2]);
}

// ---------------------------------------------------------------- describe 共通

OfxStatus describeCommon(OfxImageEffectHandle effect,
                         const char* label,
                         const char* description,
                         const char* const* contexts,
                         int contextCount) {
    OfxPropertySetHandle props = nullptr;
    gEffect->getPropertySet(effect, &props);

    gProp->propSetString(props, kOfxPropLabel, 0, label);
    gProp->propSetString(props, kOfxPropShortLabel, 0, label);
    gProp->propSetString(props, kOfxPropLongLabel, 0, label);
    gProp->propSetString(props, kOfxPropPluginDescription, 0, description);
    gProp->propSetString(props, kOfxImageEffectPluginPropGrouping, 0, "YMM4 Sample");

    for (int i = 0; i < contextCount; ++i) {
        gProp->propSetString(props, kOfxImageEffectPropSupportedContexts, i, contexts[i]);
    }

    // --- 以下4つが YMM4 の対応判定に直結する ---

    // (1) float 深度が無いと OpenFxSettingsUnsupportedFloatDepth 扱いになる
    gProp->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 0, kOfxBitDepthFloat);

    // (2) CPUレンダリング必須。GPU専用にすると UnsupportedGpuOnly 扱い。
    //     どちらも文字列プロパティである点に注意（"true"/"false"/"needed"）。
    gProp->propSetString(props, kOfxImageEffectPropCPURenderSupported, 0, "true");
    gProp->propSetString(props, kOfxImageEffectPropOpenGLRenderSupported, 0, "false");

    // (3) SingleInstance は非対応 (UnsupportedSingleInstance)
    gProp->propSetInt(props, kOfxImageEffectPluginPropSingleInstance, 0, 0);

    // (4) 前後フレーム参照は非対応 (UnsupportedTemporal)
    gProp->propSetInt(props, kOfxImageEffectPropTemporalClipAccess, 0, 0);

    gProp->propSetString(props, kOfxImageEffectPluginRenderThreadSafety, 0,
                         kOfxImageEffectRenderFullySafe);
    gProp->propSetInt(props, kOfxImageEffectPropSupportsTiles, 0, 1);
    gProp->propSetInt(props, kOfxImageEffectPropSupportsMultiResolution, 0, 1);
    return kOfxStatOK;
}

void defineClip(OfxImageEffectHandle effect, const char* name) {
    OfxPropertySetHandle props = nullptr;
    gEffect->clipDefine(effect, name, &props);
    gProp->propSetString(props, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
    gProp->propSetInt(props, kOfxImageEffectPropSupportsTiles, 0, 1);
}

OfxPropertySetHandle defineParam(OfxImageEffectHandle effect,
                                 const char* type,
                                 const char* name,
                                 const char* label,
                                 const char* hint) {
    OfxParamSetHandle set = nullptr;
    OfxPropertySetHandle props = nullptr;
    gEffect->getParamSet(effect, &set);
    gParam->paramDefine(set, type, name, &props);
    gProp->propSetString(props, kOfxPropLabel, 0, label);
    gProp->propSetString(props, kOfxParamPropHint, 0, hint);
    return props;
}

// ---------------------------------------------------------------- Tint (Filter)

OfxStatus tintDescribeInContext(OfxImageEffectHandle effect) {
    defineClip(effect, kOfxImageEffectSimpleSourceClipName);
    defineClip(effect, kOfxImageEffectOutputClipName);

    OfxPropertySetHandle p = defineParam(effect, kOfxParamTypeRGB, "tintColour", "色", "乗算する色");
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 1.0);
    gProp->propSetDouble(p, kOfxParamPropDefault, 1, 0.6);
    gProp->propSetDouble(p, kOfxParamPropDefault, 2, 0.35);

    p = defineParam(effect, kOfxParamTypeDouble, "gain", "強さ", "色の乗算量");
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 1.0);
    gProp->propSetDouble(p, kOfxParamPropMin, 0, 0.0);
    gProp->propSetDouble(p, kOfxParamPropMax, 0, 4.0);
    gProp->propSetDouble(p, kOfxParamPropDisplayMin, 0, 0.0);
    gProp->propSetDouble(p, kOfxParamPropDisplayMax, 0, 2.0);

    p = defineParam(effect, kOfxParamTypeDouble, "mix", "合成率", "0で元画像、1で全適用");
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 1.0);
    gProp->propSetDouble(p, kOfxParamPropMin, 0, 0.0);
    gProp->propSetDouble(p, kOfxParamPropMax, 0, 1.0);
    return kOfxStatOK;
}

OfxStatus tintRender(OfxImageEffectHandle instance, OfxPropertySetHandle inArgs) {
    OfxTime time = 0.0;
    OfxRectI window = {0, 0, 0, 0};
    gProp->propGetDouble(inArgs, kOfxPropTime, 0, &time);
    gProp->propGetIntN(inArgs, kOfxImageEffectPropRenderWindow, 4, &window.x1);

    OfxImageClipHandle sourceClip = nullptr;
    OfxImageClipHandle outputClip = nullptr;
    gEffect->clipGetHandle(instance, kOfxImageEffectSimpleSourceClipName, &sourceClip, nullptr);
    gEffect->clipGetHandle(instance, kOfxImageEffectOutputClipName, &outputClip, nullptr);

    Image source;
    Image output;
    if (!fetchImage(outputClip, time, output)) return kOfxStatFailed;
    const bool hasSource = fetchImage(sourceClip, time, source);

    double colour[3];
    paramRgb(instance, "tintColour", time, colour);
    const double gain = paramDouble(instance, "gain", time, 1.0);
    const double mix = std::clamp(paramDouble(instance, "mix", time, 1.0), 0.0, 1.0);

    for (int y = window.y1; y < window.y2; ++y) {
        for (int x = window.x1; x < window.x2; ++x) {
            float* dst = pixelAt(output, x, y);
            if (dst == nullptr) continue;
            const float* src = hasSource ? pixelAt(source, x, y) : nullptr;
            if (src == nullptr) {
                dst[0] = dst[1] = dst[2] = dst[3] = 0.0f;
                continue;
            }
            for (int c = 0; c < 3; ++c) {
                const double tinted = src[c] * colour[c] * gain;
                dst[c] = static_cast<float>(src[c] * (1.0 - mix) + tinted * mix);
            }
            dst[3] = src[3];
        }
    }

    releaseImage(source);
    releaseImage(output);
    return kOfxStatOK;
}

// ------------------------------------------------------------ Checker (Generator)

OfxStatus checkerDescribeInContext(OfxImageEffectHandle effect) {
    defineClip(effect, kOfxImageEffectOutputClipName);

    OfxPropertySetHandle p = defineParam(effect, kOfxParamTypeDouble, "cellSize", "マスの大きさ", "市松模様1マスのピクセル数");
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 64.0);
    gProp->propSetDouble(p, kOfxParamPropMin, 0, 1.0);
    gProp->propSetDouble(p, kOfxParamPropMax, 0, 4096.0);
    gProp->propSetDouble(p, kOfxParamPropDisplayMin, 0, 4.0);
    gProp->propSetDouble(p, kOfxParamPropDisplayMax, 0, 256.0);

    p = defineParam(effect, kOfxParamTypeDouble, "angle", "角度", "模様の回転角（度）");
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 0.0);
    gProp->propSetDouble(p, kOfxParamPropMin, 0, -360.0);
    gProp->propSetDouble(p, kOfxParamPropMax, 0, 360.0);

    p = defineParam(effect, kOfxParamTypeRGB, "colourA", "色A", "市松模様の片方の色");
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 0.95);
    gProp->propSetDouble(p, kOfxParamPropDefault, 1, 0.95);
    gProp->propSetDouble(p, kOfxParamPropDefault, 2, 0.95);

    p = defineParam(effect, kOfxParamTypeRGB, "colourB", "色B", "市松模様のもう片方の色");
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 0.20);
    gProp->propSetDouble(p, kOfxParamPropDefault, 1, 0.35);
    gProp->propSetDouble(p, kOfxParamPropDefault, 2, 0.55);
    return kOfxStatOK;
}

OfxStatus checkerRender(OfxImageEffectHandle instance, OfxPropertySetHandle inArgs) {
    OfxTime time = 0.0;
    OfxRectI window = {0, 0, 0, 0};
    gProp->propGetDouble(inArgs, kOfxPropTime, 0, &time);
    gProp->propGetIntN(inArgs, kOfxImageEffectPropRenderWindow, 4, &window.x1);

    OfxImageClipHandle outputClip = nullptr;
    gEffect->clipGetHandle(instance, kOfxImageEffectOutputClipName, &outputClip, nullptr);

    Image output;
    if (!fetchImage(outputClip, time, output)) return kOfxStatFailed;

    const double cell = std::max(1.0, paramDouble(instance, "cellSize", time, 64.0));
    const double radians = paramDouble(instance, "angle", time, 0.0) * 3.14159265358979323846 / 180.0;
    const double cosA = std::cos(radians);
    const double sinA = std::sin(radians);
    double colourA[3];
    double colourB[3];
    paramRgb(instance, "colourA", time, colourA);
    paramRgb(instance, "colourB", time, colourB);

    for (int y = window.y1; y < window.y2; ++y) {
        for (int x = window.x1; x < window.x2; ++x) {
            float* dst = pixelAt(output, x, y);
            if (dst == nullptr) continue;
            const double rx = x * cosA - y * sinA;
            const double ry = x * sinA + y * cosA;
            const long long cx = static_cast<long long>(std::floor(rx / cell));
            const long long cy = static_cast<long long>(std::floor(ry / cell));
            const double* c = (((cx + cy) & 1LL) == 0LL) ? colourA : colourB;
            dst[0] = static_cast<float>(c[0]);
            dst[1] = static_cast<float>(c[1]);
            dst[2] = static_cast<float>(c[2]);
            dst[3] = 1.0f;
        }
    }

    releaseImage(output);
    return kOfxStatOK;
}

// ------------------------------------------------------------- Wipe (Transition)

OfxStatus wipeDescribeInContext(OfxImageEffectHandle effect) {
    defineClip(effect, kOfxImageEffectTransitionSourceFromClipName);
    defineClip(effect, kOfxImageEffectTransitionSourceToClipName);
    defineClip(effect, kOfxImageEffectOutputClipName);

    // Transition コンテキストでは "Transition" パラメータの定義がプラグイン側の義務。
    // 値を書き込むのはホストで、プラグインは読むだけ（UIにも出ない）だが、
    // ここで define しないとホストが値をセットする先が無く、
    // paramGetHandle が失敗して進行度が常に0になる。
    // 公式サンプル Support/Plugins/Transition/crossFade.cpp も同じことをしている。
    defineParam(effect, kOfxParamTypeDouble, kOfxImageEffectTransitionParamName,
                "Transition", "ホストが駆動する進行度 (0..1)");

    OfxPropertySetHandle p = defineParam(effect, kOfxParamTypeDouble, "angle", "角度", "ワイプの進行方向（度）");
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 0.0);
    gProp->propSetDouble(p, kOfxParamPropMin, 0, -360.0);
    gProp->propSetDouble(p, kOfxParamPropMax, 0, 360.0);

    p = defineParam(effect, kOfxParamTypeDouble, "softness", "境界のぼかし", "境界をぼかす幅（画面比）");
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 0.05);
    gProp->propSetDouble(p, kOfxParamPropMin, 0, 0.0);
    gProp->propSetDouble(p, kOfxParamPropMax, 0, 1.0);
    return kOfxStatOK;
}

OfxStatus wipeRender(OfxImageEffectHandle instance, OfxPropertySetHandle inArgs) {
    OfxTime time = 0.0;
    OfxRectI window = {0, 0, 0, 0};
    gProp->propGetDouble(inArgs, kOfxPropTime, 0, &time);
    gProp->propGetIntN(inArgs, kOfxImageEffectPropRenderWindow, 4, &window.x1);

    OfxImageClipHandle fromClip = nullptr;
    OfxImageClipHandle toClip = nullptr;
    OfxImageClipHandle outputClip = nullptr;
    OfxPropertySetHandle clipProps = nullptr;
    gEffect->clipGetHandle(instance, kOfxImageEffectTransitionSourceFromClipName, &fromClip, nullptr);
    gEffect->clipGetHandle(instance, kOfxImageEffectTransitionSourceToClipName, &toClip, nullptr);
    gEffect->clipGetHandle(instance, kOfxImageEffectOutputClipName, &outputClip, nullptr);

    Image output;
    if (!fetchImage(outputClip, time, output)) return kOfxStatFailed;
    Image from;
    Image to;
    const bool hasFrom = fetchImage(fromClip, time, from);
    const bool hasTo = fetchImage(toClip, time, to);

    const double progress =
        std::clamp(paramDouble(instance, kOfxImageEffectTransitionParamName, time, 0.0), 0.0, 1.0);
    const double radians = paramDouble(instance, "angle", time, 0.0) * 3.14159265358979323846 / 180.0;
    const double softness = std::max(1e-4, paramDouble(instance, "softness", time, 0.05));
    const double dirX = std::cos(radians);
    const double dirY = std::sin(radians);

    // 進行方向に投影した座標を 0..1 に正規化する。
    // 基準は必ず「画面全体」= 出力クリップのRegion of Definition を使うこと。
    // output.bounds はタイル分割レンダリング時に画面の一部になるため、
    // これを基準にすると全タイルがそれぞれ独自にワイプしてしまい破綻する。
    //
    // ただし RoD は canonical 座標（フル解像度・PAR適用前）で返るのに対し、
    // レンダウィンドウと画像バウンズは pixel 座標。プレビューのように
    // renderScale が 1.0 未満だと両者がずれるので、RoD側を pixel 座標に変換する。
    OfxPointD renderScale = {1.0, 1.0};
    gProp->propGetDoubleN(inArgs, kOfxImageEffectPropRenderScale, 2, &renderScale.x);
    double par = 1.0;
    gEffect->clipGetPropertySet(outputClip, &clipProps);
    if (clipProps != nullptr) {
        gProp->propGetDouble(clipProps, kOfxImagePropPixelAspectRatio, 0, &par);
    }
    if (par <= 0.0) par = 1.0;
    if (renderScale.x <= 0.0) renderScale.x = 1.0;
    if (renderScale.y <= 0.0) renderScale.y = 1.0;

    OfxRectD rod = {0.0, 0.0, 0.0, 0.0};
    if (gEffect->clipGetRegionOfDefinition(outputClip, time, &rod) == kOfxStatOK &&
        rod.x2 > rod.x1 && rod.y2 > rod.y1) {
        rod.x1 = rod.x1 * renderScale.x / par;
        rod.x2 = rod.x2 * renderScale.x / par;
        rod.y1 = rod.y1 * renderScale.y;
        rod.y2 = rod.y2 * renderScale.y;
    } else {
        rod.x1 = output.bounds.x1;
        rod.y1 = output.bounds.y1;
        rod.x2 = output.bounds.x2;
        rod.y2 = output.bounds.y2;
    }
    const double width = std::max(1.0, rod.x2 - rod.x1);
    const double height = std::max(1.0, rod.y2 - rod.y1);
    const double span = std::abs(dirX) * width + std::abs(dirY) * height;
    const double originX = rod.x1 + (dirX < 0.0 ? width : 0.0);
    const double originY = rod.y1 + (dirY < 0.0 ? height : 0.0);
    // ぼかし幅の分だけ端まで振り切れるよう、しきい値を広げておく
    const double edge = progress * (1.0 + softness) - softness * 0.5;

    debugLog("wipe time=%.2f progress=%.4f angle=%.2f softness=%.4f "
             "scale=(%.3f,%.3f) par=%.3f window=(%d,%d,%d,%d) "
             "outBounds=(%d,%d,%d,%d) rodPixels=(%.1f,%.1f,%.1f,%.1f) "
             "hasFrom=%d hasTo=%d\n",
             time, progress, radians * 180.0 / 3.14159265358979323846, softness,
             renderScale.x, renderScale.y, par,
             window.x1, window.y1, window.x2, window.y2,
             output.bounds.x1, output.bounds.y1, output.bounds.x2, output.bounds.y2,
             rod.x1, rod.y1, rod.x2, rod.y2,
             hasFrom ? 1 : 0, hasTo ? 1 : 0);

    for (int y = window.y1; y < window.y2; ++y) {
        for (int x = window.x1; x < window.x2; ++x) {
            float* dst = pixelAt(output, x, y);
            if (dst == nullptr) continue;
            const float* a = hasFrom ? pixelAt(from, x, y) : nullptr;
            const float* b = hasTo ? pixelAt(to, x, y) : nullptr;

            const double projected = ((x - originX) * dirX + (y - originY) * dirY) / span;
            double t = (edge - projected) / softness + 0.5;
            t = std::clamp(t, 0.0, 1.0);
            t = t * t * (3.0 - 2.0 * t);  // smoothstep

            for (int c = 0; c < 4; ++c) {
                const double fa = (a != nullptr) ? a[c] : 0.0;
                const double fb = (b != nullptr) ? b[c] : 0.0;
                dst[c] = static_cast<float>(fa * (1.0 - t) + fb * t);
            }
        }
    }

    releaseImage(from);
    releaseImage(to);
    releaseImage(output);
    return kOfxStatOK;
}

// ---------------------------------------------------------------- ディスパッチ

OfxStatus fetchSuites() {
    if (gHost == nullptr) return kOfxStatErrMissingHostFeature;
    // fetchSuite は const void* を返すので const を外して受ける
    auto suite = [](const char* name, int version) {
        return const_cast<void*>(gHost->fetchSuite(gHost->host, name, version));
    };
    gEffect = static_cast<OfxImageEffectSuiteV1*>(suite(kOfxImageEffectSuite, 1));
    gProp = static_cast<OfxPropertySuiteV1*>(suite(kOfxPropertySuite, 1));
    gParam = static_cast<OfxParameterSuiteV1*>(suite(kOfxParameterSuite, 1));
    if (gEffect == nullptr || gProp == nullptr || gParam == nullptr) {
        return kOfxStatErrMissingHostFeature;
    }
    return kOfxStatOK;
}

OfxStatus pluginMain(PluginKind kind,
                     const char* action,
                     const void* handle,
                     OfxPropertySetHandle inArgs,
                     OfxPropertySetHandle /*outArgs*/) {
    if (std::strcmp(action, kOfxActionLoad) == 0) {
        return fetchSuites();
    }
    if (gEffect == nullptr) return kOfxStatErrMissingHostFeature;

    // ホストがどのアクションをどの順で送ってきているかを見るため、全アクションを記録する
    static const char* const kKindNames[kPluginCount] = {"Tint", "Checker", "Wipe"};
    debugLog("[%s] action %s\n", kKindNames[kind], action);

    OfxImageEffectHandle effect =
        reinterpret_cast<OfxImageEffectHandle>(const_cast<void*>(handle));

    if (std::strcmp(action, kOfxActionDescribe) == 0) {
        switch (kind) {
            case kTint: {
                const char* contexts[] = {kOfxImageEffectContextFilter};
                return describeCommon(effect, "YMM4 Sample Tint",
                                      "映像に色を乗算するサンプルフィルタ", contexts, 1);
            }
            case kChecker: {
                const char* contexts[] = {kOfxImageEffectContextGenerator};
                return describeCommon(effect, "YMM4 Sample Checker",
                                      "市松模様を生成するサンプルジェネレータ", contexts, 1);
            }
            case kWipe: {
                const char* contexts[] = {kOfxImageEffectContextTransition};
                return describeCommon(effect, "YMM4 Sample Wipe",
                                      "直線ワイプのサンプル場面切り替え", contexts, 1);
            }
            default:
                return kOfxStatFailed;
        }
    }

    if (std::strcmp(action, kOfxImageEffectActionDescribeInContext) == 0) {
        switch (kind) {
            case kTint: return tintDescribeInContext(effect);
            case kChecker: return checkerDescribeInContext(effect);
            case kWipe: return wipeDescribeInContext(effect);
            default: return kOfxStatFailed;
        }
    }

    if (std::strcmp(action, kOfxImageEffectActionRender) == 0) {
        switch (kind) {
            case kTint: return tintRender(effect, inArgs);
            case kChecker: return checkerRender(effect, inArgs);
            case kWipe: return wipeRender(effect, inArgs);
            default: return kOfxStatFailed;
        }
    }

    // 未処理のアクションは kOfxStatReplyDefault を返してホストの既定動作に任せる
    return kOfxStatReplyDefault;
}

void setHostFunc(OfxHost* host) { gHost = host; }

OfxStatus mainTint(const char* a, const void* h, OfxPropertySetHandle i, OfxPropertySetHandle o) {
    return pluginMain(kTint, a, h, i, o);
}
OfxStatus mainChecker(const char* a, const void* h, OfxPropertySetHandle i, OfxPropertySetHandle o) {
    return pluginMain(kChecker, a, h, i, o);
}
OfxStatus mainWipe(const char* a, const void* h, OfxPropertySetHandle i, OfxPropertySetHandle o) {
    return pluginMain(kWipe, a, h, i, o);
}

OfxPlugin gPlugins[kPluginCount] = {
    {kOfxImageEffectPluginApi, 1, "net.ymm4.sample.Tint", 1, 0, setHostFunc, mainTint},
    {kOfxImageEffectPluginApi, 1, "net.ymm4.sample.Checker", 1, 0, setHostFunc, mainChecker},
    {kOfxImageEffectPluginApi, 1, "net.ymm4.sample.Wipe", 1, 0, setHostFunc, mainWipe},
};

}  // namespace

extern "C" {

OfxExport int OfxGetNumberOfPlugins(void) { return kPluginCount; }

OfxExport OfxPlugin* OfxGetPlugin(int nth) {
    if (nth < 0 || nth >= kPluginCount) return nullptr;
    return &gPlugins[nth];
}

OfxExport OfxStatus OfxSetHost(const OfxHost* host) {
    gHost = host;
    return kOfxStatOK;
}

}  // extern "C"
