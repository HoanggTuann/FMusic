#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface MPCTrackInfo : NSObject
@property (nonatomic, copy)   NSString *title;
@property (nonatomic, copy)   NSString *artist;
@property (nonatomic, copy)   NSString *album;
@property (nonatomic, copy)   NSString *lyrics;              // lời nhúng trong tag (có thể rỗng)
@property (nonatomic, copy)   NSString *codecName;
@property (nonatomic, assign) NSInteger sampleRate;
@property (nonatomic, assign) NSInteger bitsPerSample;
@property (nonatomic, assign) double duration;
@property (nonatomic, strong, nullable) NSData *coverArt;    // bytes ảnh bìa gốc (JPEG/PNG...) lấy từ AV_DISPOSITION_ATTACHED_PIC
@end

@interface MPCLyricLine : NSObject
@property (nonatomic, assign) double time;                   // giây; -1 nếu lời không có mốc thời gian
@property (nonatomic, copy)   NSString *text;
@property (nonatomic, copy)   NSString *translit;
@end

@interface MPCLyrics : NSObject
@property (nonatomic, assign) BOOL synced;
@property (nonatomic, copy)   NSArray<MPCLyricLine *> *lines;
@end

@interface MPCExtensionInfo : NSObject
@property (nonatomic, copy)   NSString *extId;
@property (nonatomic, copy)   NSString *displayName;
@property (nonatomic, copy)   NSString *version;
@property (nonatomic, copy)   NSString *descText;
@property (nonatomic, copy)   NSString *author;
@property (nonatomic, copy)   NSString *iconPath;
@property (nonatomic, copy)   NSString *sourceUrl;
@property (nonatomic, assign) BOOL enabled;
@property (nonatomic, assign) BOOL hasSearch;
@property (nonatomic, assign) BOOL hasDownload;
@property (nonatomic, assign) BOOL hasLyrics;
@end

@interface MPCExtTrack : NSObject
@property (nonatomic, copy)   NSString *trackId;
@property (nonatomic, copy)   NSString *title;
@property (nonatomic, copy)   NSString *artist;
@property (nonatomic, copy)   NSString *album;
@property (nonatomic, assign) NSInteger durationSec;
@property (nonatomic, copy)   NSString *coverUrl;
@property (nonatomic, copy)   NSString *sourceExtId;
@property (nonatomic, copy)   NSString *externalUrl;
@end

@interface MPCExtImportResult : NSObject
@property (nonatomic, assign) BOOL ok;
@property (nonatomic, copy)   NSArray<MPCExtensionInfo *> *imported;
@property (nonatomic, copy)   NSString *error;
@end

@interface MPCExtDownloadResult : NSObject
@property (nonatomic, assign) BOOL ok;
@property (nonatomic, copy)   NSString *url;
@property (nonatomic, copy)   NSString *mimeType;
@property (nonatomic, copy)   NSString *quality;
@property (nonatomic, copy)   NSString *error;
@end

@interface MPCExtLyricsResult : NSObject
@property (nonatomic, assign) BOOL ok;
@property (nonatomic, copy)   NSString *syncedLrc;
@property (nonatomic, copy)   NSString *plainText;
@property (nonatomic, copy)   NSString *error;
@end

/// Cầu nối Objective-C++ giữa Swift và lõi C++ (FFmpeg + FFT + EQ + Lyrics + Extensions) trong thư mục core/.
@interface MusicPlayerCore : NSObject

@property (nonatomic, readonly) BOOL playing;
@property (nonatomic, readonly) BOOL ended;
@property (nonatomic, readonly) double position;
@property (nonatomic, readonly) double duration;
@property (nonatomic, readonly) NSInteger bandCount;
@property (nonatomic, readonly, strong) MPCTrackInfo *trackInfo;

- (BOOL)loadPath:(NSString *)path error:(NSError * _Nullable * _Nullable)error;
- (void)play;
- (void)pause;
- (void)seekToSeconds:(double)seconds NS_SWIFT_NAME(seekToSeconds(_:));   // giữ tên này trong Swift (không bị đổi thành seek(toSeconds:))
- (void)setSampleRate:(NSInteger)rate;

/// Gọi từ audio render thread: điền PCM vào 2 buffer planar (L/R).
- (void)pullLeft:(float *)left right:(float *)right frames:(NSInteger)frames;

/// Gọi từ main thread (~60 Hz): ghi `count` giá trị 0..1 vào `bands`, trả về mức bass 0..1.
- (float)copySpectrum:(float *)bands count:(NSInteger)count;
- (void)copyFixedBands:(float *)out count:(NSInteger)count maxFreq:(float)maxFreq;
- (void)copySpectrogram:(float *)out bins:(NSInteger)bins maxFreq:(float)maxFreq;
- (void)copyScope:(float *)out count:(NSInteger)count;

// ----- Equalizer 10 / 20 băng tần -----
@property (nonatomic, assign) BOOL eqEnabled;
@property (nonatomic, assign) NSInteger eqBandCount;
- (void)setEqGain:(float)db forBand:(NSInteger)band;         // -12 … +12 dB
- (float)eqGainForBand:(NSInteger)band;
- (void)applyEqPreset:(NSInteger)index;
+ (NSArray<NSString *> *)eqPresetNames;
+ (NSString *)eqBandLabel:(NSInteger)band count:(NSInteger)count;
+ (NSString *)backendName;

// ----- Tiện ích tĩnh (thread-safe) -----
+ (nullable MPCTrackInfo *)probePath:(NSString *)path;       // đọc nhanh metadata, không mở decoder
+ (MPCLyrics *)parseLyrics:(NSString *)text;                 // LRC có mốc thời gian hoặc văn bản thường

// ----- Extensions (.spotiflac-ext / GitHub) -----
+ (void)extConfigureRoot:(NSString *)storageRoot;
+ (NSArray<MPCExtensionInfo *> *)extList;
+ (BOOL)extSetEnabled:(NSString *)extId enabled:(BOOL)enabled;
+ (BOOL)extRemove:(NSString *)extId;
+ (MPCExtImportResult *)extImportFile:(NSString *)filePath;
+ (MPCExtImportResult *)extImportGitHub:(NSString *)repoOrUrl;
+ (NSArray<MPCExtTrack *> *)extSearchAll:(NSString *)query error:(NSString * _Nullable * _Nullable)errorOut;
+ (NSArray<MPCExtTrack *> *)extSearchYouTubeDirect:(NSString *)query error:(NSString * _Nullable * _Nullable)errorOut;
+ (void)extSetYouTubeCookie:(NSString *)cookie;
+ (NSString *)extYouTubeCookie;
+ (MPCExtDownloadResult *)extResolveDownload:(NSString *)extId track:(MPCExtTrack *)track;
+ (MPCExtLyricsResult *)extFetchLyrics:(NSString *)extId title:(NSString *)title artist:(NSString *)artist trackId:(NSString *)trackId;

@end

NS_ASSUME_NONNULL_END
