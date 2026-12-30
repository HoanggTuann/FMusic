#import "MusicPlayerCore.h"
#import <CoreFoundation/CoreFoundation.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "AudioDecoder.h"
#include "Equalizer.h"
#include "ExtensionHost.h"
#include "Lyrics.h"
#include "Player.h"
#include "Transliterator.h"

@implementation MPCTrackInfo
@end
@implementation MPCLyricLine
@end
@implementation MPCLyrics
@end
@implementation MPCExtensionInfo
@end
@implementation MPCExtTrack
@end
@implementation MPCExtImportResult
@end
@implementation MPCExtDownloadResult
@end
@implementation MPCExtLyricsResult
@end

static NSString *NS(const std::string &s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}

static MPCTrackInfo *MakeInfo(const TrackInfo &ti) {
    MPCTrackInfo *info = [MPCTrackInfo new];
    info.title = NS(ti.title);
    info.artist = NS(ti.artist);
    info.album = NS(ti.album);
    info.lyrics = NS(ti.lyrics);
    info.codecName = NS(ti.codecName);
    info.sampleRate = ti.sampleRate;
    info.bitsPerSample = ti.bitsPerSample;
    info.duration = ti.duration;
    return info;
}

static MPCExtensionInfo *MakeExtInfo(const ExtensionInfo &e) {
    MPCExtensionInfo *info = [MPCExtensionInfo new];
    info.extId = NS(e.id);
    info.displayName = NS(e.displayName);
    info.version = NS(e.version);
    info.descText = NS(e.description);
    info.author = NS(e.author);
    info.iconPath = NS(e.iconPath);
    info.sourceUrl = NS(e.sourceUrl);
    info.enabled = e.enabled;
    info.hasSearch = e.hasSearch;
    info.hasDownload = e.hasDownload;
    info.hasLyrics = e.hasLyrics;
    return info;
}

static ExtHttpResponse AppleHttpCallback(const ExtHttpRequest &req) {
    ExtHttpResponse out;
    NSString *urlStr = NS(req.url);
    NSURL *url = [NSURL URLWithString:urlStr];
    if (!url) {
        out.error = "Invalid URL";
        return out;
    }

    NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:url
                                                           cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                       timeoutInterval:std::max(3.0, req.timeoutMs / 1000.0)];
    request.HTTPMethod = NS(req.method.empty() ? "GET" : req.method);
    [request setValue:@"FMusic/1.3 (iOS)" forHTTPHeaderField:@"User-Agent"];
    for (const auto &kv : req.headers) {
        [request setValue:NS(kv.second) forHTTPHeaderField:NS(kv.first)];
    }
    if (!req.body.empty()) {
        request.HTTPBody = [NSData dataWithBytes:req.body.data() length:req.body.size()];
    }

    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    __block NSData *respData = nil;
    __block NSURLResponse *respMeta = nil;
    __block NSError *respErr = nil;

    NSURLSessionDataTask *task = [[NSURLSession sharedSession] dataTaskWithRequest:request
                                                                 completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        respData = data;
        respMeta = response;
        respErr = error;
        dispatch_semaphore_signal(sem);
    }];
    [task resume];
    dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);

    if (respErr) {
        out.error = respErr.localizedDescription.UTF8String ?: "Network error";
    }
    if ([respMeta isKindOfClass:[NSHTTPURLResponse class]]) {
        NSHTTPURLResponse *httpResp = (NSHTTPURLResponse *)respMeta;
        out.status = (int)httpResp.statusCode;
        ExtHttpResponse *outPtr = &out;
        [httpResp.allHeaderFields enumerateKeysAndObjectsUsingBlock:^(id key, id obj, BOOL *stop) {
            NSString *ks = [key description];
            NSString *vs = [obj description];
            if (ks && vs) {
                outPtr->headers.emplace_back(ks.UTF8String ?: "", vs.UTF8String ?: "");
            }
        }];
    }
    if (respData && respData.length > 0) {
        const uint8_t *bytes = (const uint8_t *)respData.bytes;
        out.rawBytes.assign(bytes, bytes + respData.length);
        out.body.assign((const char *)bytes, respData.length);
    }
    return out;
}

static ExtensionHost &SharedExtHost() {
    static std::once_flag once;
    static ExtensionHost *host = nullptr;
    std::call_once(once, []() {
        host = new ExtensionHost();
        host->setHttpCallback(AppleHttpCallback);
    });
    return *host;
}

@implementation MusicPlayerCore {
    std::unique_ptr<Player> _player;
    std::vector<float> _scratch;       // PCM interleaved tạm để tách kênh
    MPCTrackInfo *_info;
}

- (instancetype)init {
    if ((self = [super init])) {
        _player = std::make_unique<Player>();
        _scratch.resize(4096 * 2);
        _info = MakeInfo(TrackInfo());
    }
    return self;
}

- (BOOL)loadPath:(NSString *)path error:(NSError **)error {
    std::string err;
    if (!_player->load(path.UTF8String, &err)) {
        if (error) {
            NSString *msg = [NSString stringWithUTF8String:err.c_str()] ?: @"Không mở được tệp";
            *error = [NSError errorWithDomain:@"MusicPlayerCore" code:1
                                     userInfo:@{NSLocalizedDescriptionKey: msg}];
        }
        return NO;
    }
    MPCTrackInfo *info = MakeInfo(_player->info());
    const auto &c = _player->coverArt();
    info.coverArt = c.empty() ? nil : [NSData dataWithBytes:c.data() length:c.size()];
    _info = info;
    return YES;
}

- (void)play  { _player->play(); }
- (void)pause { _player->pause(); }
- (void)seekToSeconds:(double)seconds { _player->seek(seconds); }
- (void)setSampleRate:(NSInteger)rate { _player->setSampleRate((int)rate); }

- (BOOL)playing { return _player->playing(); }
- (BOOL)ended   { return _player->ended(); }
- (double)position { return _player->position(); }
- (double)duration { return _player->duration(); }
- (NSInteger)bandCount { return Player::kBands; }
- (MPCTrackInfo *)trackInfo { return _info; }

- (void)pullLeft:(float *)left right:(float *)right frames:(NSInteger)frames {
    size_t done = 0;
    const size_t total = (size_t)frames;
    while (done < total) {
        const size_t n = std::min<size_t>(4096, total - done);
        _player->pull(_scratch.data(), n);
        for (size_t i = 0; i < n; ++i) {            // interleaved -> planar
            left[done + i]  = _scratch[2 * i];
            right[done + i] = _scratch[2 * i + 1];
        }
        done += n;
    }
}

- (float)copySpectrum:(float *)bands count:(NSInteger)count {
    float tmp[Player::kBands];
    const float bass = _player->spectrum(tmp);
    const NSInteger n = std::min<NSInteger>(count, Player::kBands);
    for (NSInteger i = 0; i < n; ++i) bands[i] = tmp[i];
    return bass;
}

- (void)copyFixedBands:(float *)out count:(NSInteger)count maxFreq:(float)maxFreq {
    _player->analyzerFixedBands(out, (int)count, maxFreq);
}

- (void)copySpectrogram:(float *)out bins:(NSInteger)bins maxFreq:(float)maxFreq {
    _player->spectrogramSlice(out, (int)bins, maxFreq);
}

- (void)copyScope:(float *)out count:(NSInteger)count {
    _player->scopeSamples(out, (int)count);
}

// ----- Equalizer -----
- (BOOL)eqEnabled { return _player->eq().enabled(); }
- (void)setEqEnabled:(BOOL)on { _player->eq().setEnabled(on); }
- (NSInteger)eqBandCount { return _player->eq().bandCount(); }
- (void)setEqBandCount:(NSInteger)count { _player->eq().setBandCount((int)count); }
- (void)setEqGain:(float)db forBand:(NSInteger)band { _player->eq().setGain((int)band, db); }
- (float)eqGainForBand:(NSInteger)band { return _player->eq().gain((int)band); }
- (void)applyEqPreset:(NSInteger)index { _player->eq().applyPreset((int)index); }

+ (NSArray<NSString *> *)eqPresetNames {
    NSMutableArray *names = [NSMutableArray array];
    for (int i = 0; i < Equalizer::kPresetCount; ++i) [names addObject:NS(Equalizer::presetName(i))];
    return names;
}

+ (NSString *)eqBandLabel:(NSInteger)band count:(NSInteger)count {
    return NS(Equalizer::bandLabel((int)band, (int)count));
}

+ (NSString *)backendName {
    return NS(AudioDecoder::backendName());
}

// ----- Tiện ích tĩnh -----
+ (MPCTrackInfo *)probePath:(NSString *)path {
    TrackInfo ti;
    if (!AudioDecoder::probe(path.UTF8String, ti)) return nil;
    return MakeInfo(ti);
}

static NSString *AppleTransliterate(NSString *text, BOOL japanese) {
    if (text.length == 0) return @"";
    if (japanese) {
        CFLocaleRef jaLoc = CFLocaleCreate(kCFAllocatorDefault, CFSTR("ja"));
        CFStringTokenizerRef tok = CFStringTokenizerCreate(
            kCFAllocatorDefault, (__bridge CFStringRef)text,
            CFRangeMake(0, text.length), kCFStringTokenizerUnitWord, jaLoc
        );
        NSMutableString *out = [NSMutableString string];
        CFStringTokenizerTokenType type;
        while ((type = CFStringTokenizerAdvanceToNextToken(tok)) != kCFStringTokenizerTokenNone) {
            CFTypeRef latin = CFStringTokenizerCopyCurrentTokenAttribute(tok, kCFStringTokenizerAttributeLatinTranscription);
            CFRange r = CFStringTokenizerGetCurrentTokenRange(tok);
            if (latin && CFGetTypeID(latin) == CFStringGetTypeID()) {
                NSString *rom = (__bridge NSString *)latin;
                if (out.length > 0 && ![out hasSuffix:@" "]) [out appendString:@" "];
                [out appendString:rom];
            } else if (r.location != kCFNotFound && r.length > 0) {
                [out appendString:[text substringWithRange:NSMakeRange(r.location, r.length)]];
            }
            if (latin) CFRelease(latin);
        }
        CFRelease(tok);
        if (jaLoc) CFRelease(jaLoc);
        NSString *trimmed = [out stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        if (trimmed.length > 0 && !Transliterator::hasNonLatinScript(trimmed.UTF8String ?: "")) {
            return trimmed;
        }
    }
    NSMutableString *mut = [text mutableCopy];
    CFStringTransform((__bridge CFMutableStringRef)mut, NULL, kCFStringTransformToLatin, false);
    CFStringTransform((__bridge CFMutableStringRef)mut, NULL, kCFStringTransformStripCombiningMarks, false);
    return [mut stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
}

+ (MPCLyrics *)parseLyrics:(NSString *)text {
    Lyrics ly;
    ly.parse(text.UTF8String ?: "");
    bool songHasKana = false;
    for (const LyricLine &l : ly.lines()) {
        if (Transliterator::hasJapaneseKana(l.text)) { songHasKana = true; break; }
    }
    NSMutableArray<MPCLyricLine *> *arr = [NSMutableArray arrayWithCapacity:ly.lines().size()];
    for (const LyricLine &l : ly.lines()) {
        MPCLyricLine *line = [MPCLyricLine new];
        line.time = l.time;
        line.text = NS(l.text);
        std::string tr = l.translit;
        if (Transliterator::hasNonLatinScript(l.text) &&
            (tr.empty() || Transliterator::hasNonLatinScript(tr))) {
            NSString *native = AppleTransliterate(line.text, songHasKana ? YES : NO);
            if (native.length > 0) tr = native.UTF8String ?: tr;
        }
        line.translit = NS(tr);
        [arr addObject:line];
    }
    MPCLyrics *out = [MPCLyrics new];
    out.synced = ly.synced();
    out.lines = arr;
    return out;
}

// ----- ExtensionHost -----
+ (void)extConfigureRoot:(NSString *)storageRoot {
    SharedExtHost().setStorageRoot(storageRoot.UTF8String ?: "");
}

+ (NSArray<MPCExtensionInfo *> *)extList {
    auto list = SharedExtHost().listExtensions();
    NSMutableArray *out = [NSMutableArray arrayWithCapacity:list.size()];
    for (const auto &e : list) [out addObject:MakeExtInfo(e)];
    return out;
}

+ (BOOL)extSetEnabled:(NSString *)extId enabled:(BOOL)enabled {
    return SharedExtHost().setEnabled(extId.UTF8String ?: "", enabled) ? YES : NO;
}

+ (BOOL)extRemove:(NSString *)extId {
    return SharedExtHost().removeExtension(extId.UTF8String ?: "") ? YES : NO;
}

+ (MPCExtImportResult *)extImportFile:(NSString *)filePath {
    auto r = SharedExtHost().importArchiveFile(filePath.UTF8String ?: "");
    MPCExtImportResult *res = [MPCExtImportResult new];
    res.ok = r.ok;
    res.error = NS(r.error);
    NSMutableArray *arr = [NSMutableArray arrayWithCapacity:r.imported.size()];
    for (const auto &e : r.imported) [arr addObject:MakeExtInfo(e)];
    res.imported = arr;
    return res;
}

+ (MPCExtImportResult *)extImportGitHub:(NSString *)repoOrUrl {
    auto r = SharedExtHost().importFromGitHub(repoOrUrl.UTF8String ?: "");
    MPCExtImportResult *res = [MPCExtImportResult new];
    res.ok = r.ok;
    res.error = NS(r.error);
    NSMutableArray *arr = [NSMutableArray arrayWithCapacity:r.imported.size()];
    for (const auto &e : r.imported) [arr addObject:MakeExtInfo(e)];
    res.imported = arr;
    return res;
}

+ (NSArray<MPCExtTrack *> *)extSearchAll:(NSString *)query error:(NSString * _Nullable * _Nullable)errorOut {
    std::string err;
    auto tracks = SharedExtHost().searchAll(query.UTF8String ?: "", &err);
    if (errorOut && !err.empty()) *errorOut = NS(err);
    NSMutableArray *out = [NSMutableArray arrayWithCapacity:tracks.size()];
    for (const auto &t : tracks) {
        MPCExtTrack *tr = [MPCExtTrack new];
        tr.trackId = NS(t.id);
        tr.title = NS(t.title);
        tr.artist = NS(t.artist);
        tr.album = NS(t.album);
        tr.durationSec = t.durationSec;
        tr.coverUrl = NS(t.coverUrl);
        tr.sourceExtId = NS(t.sourceExtId);
        tr.externalUrl = NS(t.externalUrl);
        [out addObject:tr];
    }
    return out;
}

+ (NSArray<MPCExtTrack *> *)extSearchYouTubeDirect:(NSString *)query error:(NSString * _Nullable * _Nullable)errorOut {
    std::string err;
    auto tracks = SharedExtHost().searchYouTubeMusicDirect(query.UTF8String ?: "", &err);
    if (errorOut && !err.empty()) *errorOut = NS(err);
    NSMutableArray *out = [NSMutableArray arrayWithCapacity:tracks.size()];
    for (const auto &t : tracks) {
        MPCExtTrack *tr = [MPCExtTrack new];
        tr.trackId = NS(t.id);
        tr.title = NS(t.title);
        tr.artist = NS(t.artist);
        tr.album = NS(t.album);
        tr.durationSec = t.durationSec;
        tr.coverUrl = NS(t.coverUrl);
        tr.sourceExtId = NS(t.sourceExtId);
        tr.externalUrl = NS(t.externalUrl);
        [out addObject:tr];
    }
    return out;
}

+ (void)extSetYouTubeCookie:(NSString *)cookie {
    SharedExtHost().setYouTubeCookie(cookie.UTF8String ?: "");
}

+ (NSString *)extYouTubeCookie {
    return NS(SharedExtHost().youtubeCookie());
}

+ (MPCExtDownloadResult *)extResolveDownload:(NSString *)extId track:(MPCExtTrack *)track {
    ExtTrack t;
    t.id = track.trackId.UTF8String ?: "";
    t.title = track.title.UTF8String ?: "";
    t.artist = track.artist.UTF8String ?: "";
    t.album = track.album.UTF8String ?: "";
    t.externalUrl = track.externalUrl.UTF8String ?: "";
    auto r = SharedExtHost().resolveDownload(extId.UTF8String ?: "", t);
    MPCExtDownloadResult *out = [MPCExtDownloadResult new];
    out.ok = r.ok;
    out.url = NS(r.url);
    out.mimeType = NS(r.mimeType);
    out.quality = NS(r.quality);
    out.error = NS(r.error);
    return out;
}

+ (MPCExtLyricsResult *)extFetchLyrics:(NSString *)extId title:(NSString *)title artist:(NSString *)artist trackId:(NSString *)trackId {
    auto r = SharedExtHost().fetchLyrics(
        extId.UTF8String ?: "",
        title.UTF8String ?: "",
        artist.UTF8String ?: "",
        trackId.UTF8String ?: ""
    );
    MPCExtLyricsResult *out = [MPCExtLyricsResult new];
    out.ok = r.ok;
    out.syncedLrc = NS(r.syncedLrc);
    out.plainText = NS(r.plainText);
    out.error = NS(r.error);
    return out;
}

@end
