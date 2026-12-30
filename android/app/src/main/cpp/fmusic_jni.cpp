#include <jni.h>
#include <android/log.h>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "Player.h"
#include "AudioDecoder.h"
#include "Equalizer.h"
#include "ExtensionHost.h"
#include "Lyrics.h"
#include "Transliterator.h"

#define TAG "FMusic"

namespace {

JavaVM* g_jvm = nullptr;
std::mutex g_extMutex;
std::unique_ptr<ExtensionHost> g_extHost;

JNIEnv* attachCurrentThread(bool& didAttach) {
    didAttach = false;
    if (!g_jvm) return nullptr;
    JNIEnv* env = nullptr;
    jint rc = g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (rc == JNI_OK) return env;
    if (rc == JNI_EDETACHED) {
        if (g_jvm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
            didAttach = true;
            return env;
        }
    }
    return nullptr;
}

// Chuyển UTF-8 sang jstring qua UTF-16 để tránh lỗi CheckJNI (Modified UTF-8) với emoji 4-byte hoặc tag lỗi encoding.
jstring toJString(JNIEnv* env, const std::string& utf8) {
    if (utf8.empty()) return env->NewString(reinterpret_cast<const jchar*>(u""), 0);
    std::vector<jchar> out;
    out.reserve(utf8.size());
    const auto* s = reinterpret_cast<const uint8_t*>(utf8.data());
    const size_t n = utf8.size();
    size_t i = 0;
    while (i < n) {
        uint32_t cp = 0xFFFD;
        uint8_t c = s[i];
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c >> 5) == 0x6 && i + 1 < n && (s[i + 1] & 0xC0) == 0x80) {
            cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F);
            i += 2;
        } else if ((c >> 4) == 0xE && i + 2 < n && (s[i + 1] & 0xC0) == 0x80 && (s[i + 2] & 0xC0) == 0x80) {
            cp = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
            i += 3;
        } else if ((c >> 3) == 0x1E && i + 3 < n && (s[i + 1] & 0xC0) == 0x80 &&
                   (s[i + 2] & 0xC0) == 0x80 && (s[i + 3] & 0xC0) == 0x80) {
            cp = ((c & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
            i += 4;
        } else {
            i += 1;
        }
        if (cp <= 0xFFFF) {
            if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
            out.push_back(static_cast<jchar>(cp));
        } else if (cp <= 0x10FFFF) {
            cp -= 0x10000;
            out.push_back(static_cast<jchar>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<jchar>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(0xFFFD);
        }
    }
    return env->NewString(out.data(), static_cast<jsize>(out.size()));
}

std::string fromJString(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}

jobject makeTrackInfoObj(JNIEnv* env, const TrackInfo& ti, const std::vector<uint8_t>* cover) {
    jclass cls = env->FindClass("com/fmusic/TrackInfoData");
    if (!cls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return nullptr;
    }
    jmethodID ctor = env->GetMethodID(
        cls, "<init>",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;DI[BLjava/lang/String;I)V"
    );
    if (!ctor) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return nullptr;
    }
    jstring title = toJString(env, ti.title);
    jstring artist = toJString(env, ti.artist);
    jstring album = toJString(env, ti.album);
    jstring lyrics = toJString(env, ti.lyrics);
    jstring codec = toJString(env, ti.codecName);

    jbyteArray coverArr = nullptr;
    if (cover && !cover->empty()) {
        coverArr = env->NewByteArray(static_cast<jsize>(cover->size()));
        if (coverArr) {
            env->SetByteArrayRegion(coverArr, 0, static_cast<jsize>(cover->size()),
                                    reinterpret_cast<const jbyte*>(cover->data()));
        }
    }

    jobject obj = env->NewObject(
        cls, ctor, title, artist, album, lyrics,
        static_cast<jdouble>(ti.duration),
        static_cast<jint>(ti.sampleRate),
        coverArr,
        codec,
        static_cast<jint>(ti.bitsPerSample)
    );

    if (title) env->DeleteLocalRef(title);
    if (artist) env->DeleteLocalRef(artist);
    if (album) env->DeleteLocalRef(album);
    if (lyrics) env->DeleteLocalRef(lyrics);
    if (codec) env->DeleteLocalRef(codec);
    if (coverArr) env->DeleteLocalRef(coverArr);
    return obj;
}

jobject makeExtInfoObj(JNIEnv* env, const ExtensionInfo& info) {
    jclass cls = env->FindClass("com/fmusic/ExtInfoData");
    if (!cls) return nullptr;
    jmethodID ctor = env->GetMethodID(
        cls, "<init>",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;ZZZZ)V"
    );
    jstring jId = toJString(env, info.id);
    jstring jName = toJString(env, info.displayName);
    jstring jVer = toJString(env, info.version);
    jstring jDesc = toJString(env, info.description);
    jstring jAuth = toJString(env, info.author);
    jstring jIcon = toJString(env, info.iconPath);
    jstring jSrc = toJString(env, info.sourceUrl);
    jobject obj = env->NewObject(
        cls, ctor, jId, jName, jVer, jDesc, jAuth, jIcon, jSrc,
        static_cast<jboolean>(info.enabled),
        static_cast<jboolean>(info.hasSearch),
        static_cast<jboolean>(info.hasDownload),
        static_cast<jboolean>(info.hasLyrics)
    );
    env->DeleteLocalRef(jId);
    env->DeleteLocalRef(jName);
    env->DeleteLocalRef(jVer);
    env->DeleteLocalRef(jDesc);
    env->DeleteLocalRef(jAuth);
    env->DeleteLocalRef(jIcon);
    env->DeleteLocalRef(jSrc);
    return obj;
}

jobjectArray makeExtInfoArray(JNIEnv* env, const std::vector<ExtensionInfo>& list) {
    jclass cls = env->FindClass("com/fmusic/ExtInfoData");
    jobjectArray arr = env->NewObjectArray(static_cast<jsize>(list.size()), cls, nullptr);
    for (size_t i = 0; i < list.size(); ++i) {
        jobject item = makeExtInfoObj(env, list[i]);
        env->SetObjectArrayElement(arr, static_cast<jsize>(i), item);
        if (item) env->DeleteLocalRef(item);
    }
    return arr;
}

jobject makeExtImportObj(JNIEnv* env, const ExtImportResult& res) {
    jclass cls = env->FindClass("com/fmusic/ExtImportData");
    jmethodID ctor = env->GetMethodID(cls, "<init>", "(Z[Lcom/fmusic/ExtInfoData;Ljava/lang/String;)V");
    jobjectArray arr = makeExtInfoArray(env, res.imported);
    jstring jErr = toJString(env, res.error);
    jobject obj = env->NewObject(cls, ctor, static_cast<jboolean>(res.ok), arr, jErr);
    env->DeleteLocalRef(arr);
    env->DeleteLocalRef(jErr);
    return obj;
}

jobject makeExtSearchObj(JNIEnv* env, const std::vector<ExtTrack>& tracks, const std::string& err) {
    jclass itemCls = env->FindClass("com/fmusic/ExtTrackData");
    jmethodID itemCtor = env->GetMethodID(
        itemCls, "<init>",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;ILjava/lang/String;Ljava/lang/String;Ljava/lang/String;)V"
    );
    jobjectArray arr = env->NewObjectArray(static_cast<jsize>(tracks.size()), itemCls, nullptr);
    for (size_t i = 0; i < tracks.size(); ++i) {
        const auto& t = tracks[i];
        jstring jId = toJString(env, t.id);
        jstring jTitle = toJString(env, t.title);
        jstring jArtist = toJString(env, t.artist);
        jstring jAlbum = toJString(env, t.album);
        jstring jCover = toJString(env, t.coverUrl);
        jstring jExtId = toJString(env, t.sourceExtId);
        jstring jExtUrl = toJString(env, t.externalUrl);
        jobject obj = env->NewObject(
            itemCls, itemCtor, jId, jTitle, jArtist, jAlbum,
            static_cast<jint>(t.durationSec), jCover, jExtId, jExtUrl
        );
        env->SetObjectArrayElement(arr, static_cast<jsize>(i), obj);
        env->DeleteLocalRef(jId);
        env->DeleteLocalRef(jTitle);
        env->DeleteLocalRef(jArtist);
        env->DeleteLocalRef(jAlbum);
        env->DeleteLocalRef(jCover);
        env->DeleteLocalRef(jExtId);
        env->DeleteLocalRef(jExtUrl);
        if (obj) env->DeleteLocalRef(obj);
    }
    jclass resCls = env->FindClass("com/fmusic/ExtSearchData");
    jmethodID resCtor = env->GetMethodID(resCls, "<init>", "([Lcom/fmusic/ExtTrackData;Ljava/lang/String;)V");
    jstring jErr = toJString(env, err);
    jobject out = env->NewObject(resCls, resCtor, arr, jErr);
    env->DeleteLocalRef(arr);
    env->DeleteLocalRef(jErr);
    return out;
}

ExtHttpResponse androidHttpCallback(const ExtHttpRequest& req) {
    ExtHttpResponse out;
    bool didAttach = false;
    JNIEnv* env = attachCurrentThread(didAttach);
    if (!env) {
        out.error = "JNI environment unavailable";
        return out;
    }

    jclass cls = env->FindClass("com/fmusic/MusicPlayerCore");
    jclass strCls = env->FindClass("java/lang/String");
    if (!cls || !strCls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (didAttach) g_jvm->DetachCurrentThread();
        out.error = "MusicPlayerCore class not found";
        return out;
    }

    jmethodID mid = env->GetStaticMethodID(
        cls, "performHttp",
        "(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;I)Lcom/fmusic/ExtHttpNativeResponse;"
    );
    if (!mid) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (didAttach) g_jvm->DetachCurrentThread();
        out.error = "performHttp method not found";
        return out;
    }

    jstring jMethod = toJString(env, req.method);
    jstring jUrl = toJString(env, req.url);
    jstring jBody = toJString(env, req.body);

    jobjectArray jKeys = env->NewObjectArray(static_cast<jsize>(req.headers.size()), strCls, nullptr);
    jobjectArray jVals = env->NewObjectArray(static_cast<jsize>(req.headers.size()), strCls, nullptr);
    for (size_t i = 0; i < req.headers.size(); ++i) {
        jstring k = toJString(env, req.headers[i].first);
        jstring v = toJString(env, req.headers[i].second);
        env->SetObjectArrayElement(jKeys, static_cast<jsize>(i), k);
        env->SetObjectArrayElement(jVals, static_cast<jsize>(i), v);
        env->DeleteLocalRef(k);
        env->DeleteLocalRef(v);
    }

    jobject respObj = env->CallStaticObjectMethod(
        cls, mid, jMethod, jUrl, jKeys, jVals, jBody, static_cast<jint>(req.timeoutMs)
    );

    env->DeleteLocalRef(jMethod);
    env->DeleteLocalRef(jUrl);
    env->DeleteLocalRef(jBody);
    env->DeleteLocalRef(jKeys);
    env->DeleteLocalRef(jVals);

    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        out.error = "Java HTTP exception";
    } else if (respObj) {
        jclass respCls = env->GetObjectClass(respObj);
        jfieldID fStatus = env->GetFieldID(respCls, "status", "I");
        jfieldID fKeys = env->GetFieldID(respCls, "headerKeys", "[Ljava/lang/String;");
        jfieldID fVals = env->GetFieldID(respCls, "headerVals", "[Ljava/lang/String;");
        jfieldID fBytes = env->GetFieldID(respCls, "rawBytes", "[B");
        jfieldID fError = env->GetFieldID(respCls, "error", "Ljava/lang/String;");

        out.status = static_cast<int>(env->GetIntField(respObj, fStatus));
        out.error = fromJString(env, static_cast<jstring>(env->GetObjectField(respObj, fError)));

        auto bytesArr = static_cast<jbyteArray>(env->GetObjectField(respObj, fBytes));
        if (bytesArr) {
            jsize len = env->GetArrayLength(bytesArr);
            out.rawBytes.resize(static_cast<size_t>(len));
            if (len > 0) {
                env->GetByteArrayRegion(bytesArr, 0, len, reinterpret_cast<jbyte*>(out.rawBytes.data()));
                out.body.assign(reinterpret_cast<const char*>(out.rawBytes.data()), out.rawBytes.size());
            }
            env->DeleteLocalRef(bytesArr);
        }

        auto rk = static_cast<jobjectArray>(env->GetObjectField(respObj, fKeys));
        auto rv = static_cast<jobjectArray>(env->GetObjectField(respObj, fVals));
        if (rk && rv) {
            jsize hlen = std::min(env->GetArrayLength(rk), env->GetArrayLength(rv));
            for (jsize i = 0; i < hlen; ++i) {
                auto ks = static_cast<jstring>(env->GetObjectArrayElement(rk, i));
                auto vs = static_cast<jstring>(env->GetObjectArrayElement(rv, i));
                out.headers.emplace_back(fromJString(env, ks), fromJString(env, vs));
                if (ks) env->DeleteLocalRef(ks);
                if (vs) env->DeleteLocalRef(vs);
            }
        }
        if (rk) env->DeleteLocalRef(rk);
        if (rv) env->DeleteLocalRef(rv);
        env->DeleteLocalRef(respObj);
    }

    if (didAttach) g_jvm->DetachCurrentThread();
    return out;
}

ExtensionHost* getExtHost() {
    std::lock_guard<std::mutex> lock(g_extMutex);
    if (!g_extHost) {
        g_extHost = std::make_unique<ExtensionHost>();
        g_extHost->setHttpCallback(androidHttpCallback);
    }
    return g_extHost.get();
}

} // namespace

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    g_jvm = vm;
    return JNI_VERSION_1_6;
}

extern "C" {

JNIEXPORT jlong JNICALL
Java_com_fmusic_MusicPlayerCore_create(JNIEnv*, jobject) {
    return reinterpret_cast<jlong>(new Player());
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_destroy(JNIEnv*, jobject, jlong h) {
    delete reinterpret_cast<Player*>(h);
}

JNIEXPORT jboolean JNICALL
Java_com_fmusic_MusicPlayerCore_loadPath(JNIEnv* env, jobject, jlong h, jstring path) {
    if (!h || !path) return JNI_FALSE;
    const char* p = env->GetStringUTFChars(path, nullptr);
    bool ok = reinterpret_cast<Player*>(h)->load(p ? p : "");
    if (p) env->ReleaseStringUTFChars(path, p);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_getTrackInfo(JNIEnv* env, jobject, jlong h) {
    if (!h) return nullptr;
    auto* player = reinterpret_cast<Player*>(h);
    return makeTrackInfoObj(env, player->info(), &player->coverArt());
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_play(JNIEnv*, jobject, jlong h) {
    if (h) reinterpret_cast<Player*>(h)->play();
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_pause(JNIEnv*, jobject, jlong h) {
    if (h) reinterpret_cast<Player*>(h)->pause();
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_seekToSeconds(JNIEnv*, jobject, jlong h, jdouble s) {
    if (h) reinterpret_cast<Player*>(h)->seek(s);
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_setSampleRate(JNIEnv*, jobject, jlong h, jint rate) {
    if (h) reinterpret_cast<Player*>(h)->setSampleRate(static_cast<int>(rate));
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_pullInterleaved(JNIEnv* env, jobject, jlong h, jfloatArray buf, jint frames) {
    if (!h || !buf || frames <= 0) return;
    jfloat* p = env->GetFloatArrayElements(buf, nullptr);
    if (p) {
        reinterpret_cast<Player*>(h)->pull(p, static_cast<size_t>(frames));
        env->ReleaseFloatArrayElements(buf, p, 0);
    }
}

JNIEXPORT jfloat JNICALL
Java_com_fmusic_MusicPlayerCore_copySpectrum(JNIEnv* env, jobject, jlong h, jfloatArray bands) {
    if (!h || !bands) return 0.f;
    jfloat* p = env->GetFloatArrayElements(bands, nullptr);
    float bass = 0.f;
    if (p) {
        bass = reinterpret_cast<Player*>(h)->spectrum(p);
        env->ReleaseFloatArrayElements(bands, p, 0);
    }
    return bass;
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_copyFixedBands(JNIEnv* env, jobject, jlong h, jfloatArray out, jfloat maxFreq) {
    if (!h || !out) return;
    jsize len = env->GetArrayLength(out);
    jfloat* p = env->GetFloatArrayElements(out, nullptr);
    if (p) {
        reinterpret_cast<Player*>(h)->analyzerFixedBands(p, static_cast<int>(len), maxFreq);
        env->ReleaseFloatArrayElements(out, p, 0);
    }
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_copySpectrogram(JNIEnv* env, jobject, jlong h, jfloatArray out, jfloat maxFreq) {
    if (!h || !out) return;
    jsize len = env->GetArrayLength(out);
    jfloat* p = env->GetFloatArrayElements(out, nullptr);
    if (p) {
        reinterpret_cast<Player*>(h)->spectrogramSlice(p, static_cast<int>(len), maxFreq);
        env->ReleaseFloatArrayElements(out, p, 0);
    }
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_copyScope(JNIEnv* env, jobject, jlong h, jfloatArray out) {
    if (!h || !out) return;
    jsize len = env->GetArrayLength(out);
    jfloat* p = env->GetFloatArrayElements(out, nullptr);
    if (p) {
        reinterpret_cast<Player*>(h)->scopeSamples(p, static_cast<int>(len));
        env->ReleaseFloatArrayElements(out, p, 0);
    }
}

JNIEXPORT jdouble JNICALL
Java_com_fmusic_MusicPlayerCore_getPosition(JNIEnv*, jobject, jlong h) {
    return h ? reinterpret_cast<Player*>(h)->position() : 0.0;
}

JNIEXPORT jdouble JNICALL
Java_com_fmusic_MusicPlayerCore_getDuration(JNIEnv*, jobject, jlong h) {
    return h ? reinterpret_cast<Player*>(h)->duration() : 0.0;
}

JNIEXPORT jboolean JNICALL
Java_com_fmusic_MusicPlayerCore_isPlaying(JNIEnv*, jobject, jlong h) {
    return (h && reinterpret_cast<Player*>(h)->playing()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_fmusic_MusicPlayerCore_isEnded(JNIEnv*, jobject, jlong h) {
    return (h && reinterpret_cast<Player*>(h)->ended()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_setEqEnabled(JNIEnv*, jobject, jlong h, jboolean on) {
    if (h) reinterpret_cast<Player*>(h)->eq().setEnabled(on == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_setEqGain(JNIEnv*, jobject, jlong h, jint band, jfloat db) {
    if (h) reinterpret_cast<Player*>(h)->eq().setGain(band, db);
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_applyEqPreset(JNIEnv*, jobject, jlong h, jint idx) {
    if (h) reinterpret_cast<Player*>(h)->eq().applyPreset(idx);
}

JNIEXPORT jfloat JNICALL
Java_com_fmusic_MusicPlayerCore_getEqGain(JNIEnv*, jobject, jlong h, jint band) {
    return h ? reinterpret_cast<Player*>(h)->eq().gain(band) : 0.f;
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_setEqBandCount(JNIEnv*, jobject, jlong h, jint count) {
    if (h) reinterpret_cast<Player*>(h)->eq().setBandCount(count);
}

JNIEXPORT jint JNICALL
Java_com_fmusic_MusicPlayerCore_getEqBandCount(JNIEnv*, jobject, jlong h) {
    return h ? reinterpret_cast<Player*>(h)->eq().bandCount() : Equalizer::kBands;
}

JNIEXPORT jstring JNICALL
Java_com_fmusic_MusicPlayerCore_getEqBandLabel(JNIEnv* env, jclass, jint band, jint count) {
    return toJString(env, Equalizer::bandLabel(band, count));
}

JNIEXPORT jstring JNICALL
Java_com_fmusic_MusicPlayerCore_getBackendName(JNIEnv* env, jclass) {
    return toJString(env, AudioDecoder::backendName());
}

JNIEXPORT jboolean JNICALL
Java_com_fmusic_MusicPlayerCore_hasNonLatinScript(JNIEnv* env, jclass, jstring text) {
    return Transliterator::hasNonLatinScript(fromJString(env, text)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jobjectArray JNICALL
Java_com_fmusic_MusicPlayerCore_getEqPresetNames(JNIEnv* env, jclass) {
    jclass strCls = env->FindClass("java/lang/String");
    if (!strCls) return nullptr;
    jobjectArray arr = env->NewObjectArray(Equalizer::kPresetCount, strCls, nullptr);
    for (int i = 0; i < Equalizer::kPresetCount; ++i) {
        const char* name = Equalizer::presetName(i);
        jstring s = toJString(env, name ? name : "");
        env->SetObjectArrayElement(arr, i, s);
        if (s) env->DeleteLocalRef(s);
    }
    return arr;
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_probePath(JNIEnv* env, jclass, jstring path) {
    if (!path) return nullptr;
    const char* p = env->GetStringUTFChars(path, nullptr);
    TrackInfo ti;
    bool ok = AudioDecoder::probe(p ? p : "", ti);
    if (p) env->ReleaseStringUTFChars(path, p);
    if (!ok) return nullptr;
    return makeTrackInfoObj(env, ti, nullptr);
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_parseLyrics(JNIEnv* env, jclass, jstring text) {
    Lyrics l;
    if (text) {
        const char* t = env->GetStringUTFChars(text, nullptr);
        if (t) {
            l.parse(t);
            env->ReleaseStringUTFChars(text, t);
        }
    }

    jclass listCls = env->FindClass("java/util/ArrayList");
    if (!listCls) return nullptr;
    jmethodID listCtor = env->GetMethodID(listCls, "<init>", "()V");
    jmethodID listAdd = env->GetMethodID(listCls, "add", "(Ljava/lang/Object;)Z");
    jobject list = env->NewObject(listCls, listCtor);

    jclass lineCls = env->FindClass("com/fmusic/LyricLineData");
    if (!lineCls) return nullptr;
    jmethodID lineCtor = env->GetMethodID(lineCls, "<init>", "(DLjava/lang/String;Ljava/lang/String;)V");

    for (const auto& item : l.lines()) {
        jstring s = toJString(env, item.text);
        jstring tr = toJString(env, item.translit);
        jobject lineObj = env->NewObject(lineCls, lineCtor, static_cast<jdouble>(item.time), s, tr);
        env->CallBooleanMethod(list, listAdd, lineObj);
        if (s) env->DeleteLocalRef(s);
        if (tr) env->DeleteLocalRef(tr);
        if (lineObj) env->DeleteLocalRef(lineObj);
    }

    jclass resCls = env->FindClass("com/fmusic/LyricsData");
    if (!resCls) return nullptr;
    jmethodID resCtor = env->GetMethodID(resCls, "<init>", "(ZLjava/util/List;)V");
    return env->NewObject(resCls, resCtor, static_cast<jboolean>(l.synced()), list);
}

// ─── ExtensionHost JNI ───────────────────────────────────────────────────────

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_extInit(JNIEnv* env, jclass, jstring storageRoot) {
    getExtHost()->setStorageRoot(fromJString(env, storageRoot));
}

JNIEXPORT jobjectArray JNICALL
Java_com_fmusic_MusicPlayerCore_extList(JNIEnv* env, jclass) {
    return makeExtInfoArray(env, getExtHost()->listExtensions());
}

JNIEXPORT jboolean JNICALL
Java_com_fmusic_MusicPlayerCore_extSetEnabled(JNIEnv* env, jclass, jstring extId, jboolean enabled) {
    return getExtHost()->setEnabled(fromJString(env, extId), enabled == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_fmusic_MusicPlayerCore_extRemove(JNIEnv* env, jclass, jstring extId) {
    return getExtHost()->removeExtension(fromJString(env, extId)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_extImportFile(JNIEnv* env, jclass, jstring filePath) {
    return makeExtImportObj(env, getExtHost()->importArchiveFile(fromJString(env, filePath)));
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_extImportGitHub(JNIEnv* env, jclass, jstring repoOrUrl) {
    return makeExtImportObj(env, getExtHost()->importFromGitHub(fromJString(env, repoOrUrl)));
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_extSearchAll(JNIEnv* env, jclass, jstring query) {
    std::string err;
    auto tracks = getExtHost()->searchAll(fromJString(env, query), &err);
    return makeExtSearchObj(env, tracks, err);
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_extSearchYouTubeDirect(JNIEnv* env, jclass, jstring query) {
    std::string err;
    auto tracks = getExtHost()->searchYouTubeMusicDirect(fromJString(env, query), &err);
    return makeExtSearchObj(env, tracks, err);
}

JNIEXPORT void JNICALL
Java_com_fmusic_MusicPlayerCore_extSetYouTubeCookie(JNIEnv* env, jclass, jstring cookie) {
    getExtHost()->setYouTubeCookie(fromJString(env, cookie));
}

JNIEXPORT jstring JNICALL
Java_com_fmusic_MusicPlayerCore_extGetYouTubeCookie(JNIEnv* env, jclass) {
    return toJString(env, getExtHost()->youtubeCookie());
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_extSearch(JNIEnv* env, jclass, jstring extId, jstring query) {
    std::string err;
    auto tracks = getExtHost()->search(fromJString(env, extId), fromJString(env, query), &err);
    return makeExtSearchObj(env, tracks, err);
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_extResolveDownload(JNIEnv* env, jclass, jstring extId,
                                                   jstring trackId, jstring title,
                                                   jstring artist, jstring album,
                                                   jstring externalUrl) {
    ExtTrack t;
    t.id = fromJString(env, trackId);
    t.title = fromJString(env, title);
    t.artist = fromJString(env, artist);
    t.album = fromJString(env, album);
    t.externalUrl = fromJString(env, externalUrl);
    ExtDownloadResult r = getExtHost()->resolveDownload(fromJString(env, extId), t);

    jclass cls = env->FindClass("com/fmusic/ExtDownloadData");
    jmethodID ctor = env->GetMethodID(
        cls, "<init>", "(ZLjava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V"
    );
    jstring jUrl = toJString(env, r.url);
    jstring jMime = toJString(env, r.mimeType);
    jstring jQual = toJString(env, r.quality);
    jstring jErr = toJString(env, r.error);
    jobject obj = env->NewObject(cls, ctor, static_cast<jboolean>(r.ok), jUrl, jMime, jQual, jErr);
    env->DeleteLocalRef(jUrl);
    env->DeleteLocalRef(jMime);
    env->DeleteLocalRef(jQual);
    env->DeleteLocalRef(jErr);
    return obj;
}

JNIEXPORT jobject JNICALL
Java_com_fmusic_MusicPlayerCore_extFetchLyrics(JNIEnv* env, jclass, jstring extId,
                                               jstring title, jstring artist, jstring trackId) {
    ExtLyricsResult r = getExtHost()->fetchLyrics(
        fromJString(env, extId),
        fromJString(env, title),
        fromJString(env, artist),
        fromJString(env, trackId)
    );
    jclass cls = env->FindClass("com/fmusic/ExtLyricsData");
    jmethodID ctor = env->GetMethodID(cls, "<init>", "(ZLjava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
    jstring jSync = toJString(env, r.syncedLrc);
    jstring jPlain = toJString(env, r.plainText);
    jstring jErr = toJString(env, r.error);
    jobject obj = env->NewObject(cls, ctor, static_cast<jboolean>(r.ok), jSync, jPlain, jErr);
    env->DeleteLocalRef(jSync);
    env->DeleteLocalRef(jPlain);
    env->DeleteLocalRef(jErr);
    return obj;
}

} // extern "C"
