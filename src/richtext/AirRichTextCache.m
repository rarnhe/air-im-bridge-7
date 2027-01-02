#import "AirRichTextCache.h"
#import "air_math_layout_core.h"

#import <pthread.h>
#import <string.h>

static uint32_t AirPackColorRGBA(UIColor *color, BOOL fallbackLight) {
    if (!color) {
        return fallbackLight ? 0xFFFFFFFEu : 0x000000FEu;
    }
    CGFloat r = 0.0, g = 0.0, b = 0.0, a = 1.0;
    if ([color getRed:&r green:&g blue:&b alpha:&a]) {
        /* RGB color space */
    } else {
        CGFloat w = 0.0;
        if ([color getWhite:&w alpha:&a]) {
            r = w;
            g = w;
            b = w;
        } else {
            return fallbackLight ? 0xFFFFFFFDu : 0x000000FDu;
        }
    }
    if (r < 0.0) r = 0.0; else if (r > 1.0) r = 1.0;
    if (g < 0.0) g = 0.0; else if (g > 1.0) g = 1.0;
    if (b < 0.0) b = 0.0; else if (b > 1.0) b = 1.0;
    if (a < 0.0) a = 0.0; else if (a > 1.0) a = 1.0;

    uint32_t ri = (uint32_t)(r * 255.0 + 0.5) & 0xFFu;
    uint32_t gi = (uint32_t)(g * 255.0 + 0.5) & 0xFFu;
    uint32_t bi = (uint32_t)(b * 255.0 + 0.5) & 0xFFu;
    uint32_t ai = (uint32_t)(a * 255.0 + 0.5) & 0xFFu;
    return (ri << 24) | (gi << 16) | (bi << 8) | ai;
}

@interface AirRichTextCache () <NSCacheDelegate>
@end

@implementation AirRichTextCache {
    NSCache *_renderedCache;
    NSCache *_mathCache;
    NSCache *_markdownCache;
    pthread_mutex_t _statsLock;
    AirRichTextCacheStats _stats;
    NSUInteger _renderedEvictions;
    NSUInteger _mathEvictions;
    NSUInteger _markdownEvictions;
    NSUInteger _manualPurges;
}

+ (instancetype)sharedCache {
    static AirRichTextCache *sShared = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        sShared = [[AirRichTextCache alloc] init];
    });
    return sShared;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        pthread_mutex_init(&_statsLock, NULL);
        memset(&_stats, 0, sizeof(_stats));

        _renderedCache = [[NSCache alloc] init];
        _renderedCache.name = @"AirRichText.RenderedCache";
        _renderedCache.countLimit = AIR_CACHE_RENDERED_COUNT_LIMIT;
        _renderedCache.totalCostLimit = AIR_CACHE_RENDERED_COST_LIMIT;
        _renderedCache.delegate = self;

        _mathCache = [[NSCache alloc] init];
        _mathCache.name = @"AirRichText.MathCache";
        _mathCache.countLimit = AIR_CACHE_MATH_COUNT_LIMIT;
        _mathCache.totalCostLimit = AIR_CACHE_MATH_COST_LIMIT;
        _mathCache.delegate = self;

        _markdownCache = [[NSCache alloc] init];
        _markdownCache.name = @"AirRichText.MarkdownCache";
        _markdownCache.countLimit = AIR_CACHE_MARKDOWN_COUNT_LIMIT;
        _markdownCache.totalCostLimit = AIR_CACHE_MARKDOWN_COST_LIMIT;
        _markdownCache.delegate = self;

        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(handleMemoryWarning:)
                                                     name:UIApplicationDidReceiveMemoryWarningNotification
                                                   object:nil];
    }
    return self;
}

- (void)dealloc {
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    _renderedCache.delegate = nil;
    _mathCache.delegate = nil;
    _markdownCache.delegate = nil;
    pthread_mutex_destroy(&_statsLock);
}

#pragma mark - Memory Warning & NSCacheDelegate

- (void)handleMemoryWarning:(NSNotification *)notification {
    (void)notification;
    [_renderedCache removeAllObjects];
    [_mathCache removeAllObjects];
    [_markdownCache removeAllObjects];

    pthread_mutex_lock(&_statsLock);
    _stats.memoryWarningPurges++;
    NSUInteger warnCount = _stats.memoryWarningPurges;
    NSUInteger rEvict = _renderedEvictions;
    NSUInteger mEvict = _mathEvictions;
    NSUInteger mdEvict = _markdownEvictions;
    pthread_mutex_unlock(&_statsLock);

    AirRichTextDiagLog(AIR_LOG_TAG_MATH_CACHE,
                       @"Memory warning purge completed (warnings=%lu evictions=r:%lu/m:%lu/md:%lu)",
                       (unsigned long)warnCount,
                       (unsigned long)rEvict,
                       (unsigned long)mEvict,
                       (unsigned long)mdEvict);
}

- (void)cache:(NSCache *)cache willEvictObject:(id)obj {
    (void)obj;
    pthread_mutex_lock(&_statsLock);
    if (cache == _renderedCache) {
        _renderedEvictions++;
    } else if (cache == _mathCache) {
        _mathEvictions++;
    } else if (cache == _markdownCache) {
        _markdownEvictions++;
    }
    pthread_mutex_unlock(&_statsLock);
}

#pragma mark - Tier 1: Final Rendered NSAttributedString Cache

- (NSString *)renderedCacheKeyForText:(NSString *)rawText
                              context:(AirRichTextRenderContext *)context {
    if (!rawText || rawText.length == 0 || !context || context.disableRichText) {
        return nil;
    }
    if ([context isProtectedConfigConversation]) {
        return nil;
    }
    if (context.chatIdentifier.length > 0 &&
        air_richtext_is_protected_account([context.chatIdentifier UTF8String])) {
        return nil;
    }

    NSData *utf8Data = [rawText dataUsingEncoding:NSUTF8StringEncoding];
    if (!utf8Data || utf8Data.length == 0) {
        return nil;
    }

    UIFont *font = context.baseFont;
    const char *fontName = (font && font.fontName.length > 0) ? [font.fontName UTF8String] : "sys";
    CGFloat fontSize = (font && font.pointSize > 0.0f) ? font.pointSize : 16.0f;
    CGFloat availWidth = (context.availableWidth > 0.0f) ? context.availableWidth : AIR_MATH_DEFAULT_MAX_WIDTH;
    uint32_t rgba = AirPackColorRGBA(context.baseTextColor, context.isLightText);

    AirCacheKeyParams params;
    memset(&params, 0, sizeof(params));
    params.content = (const char *)utf8Data.bytes;
    params.contentLen = utf8Data.length;
    params.fontName = fontName;
    params.fontSize = (double)fontSize;
    params.contentKind = 1;
    params.mathMode = AIR_MATH_MODE_INLINE;
    params.maxWidth = (double)availWidth;
    params.textColorRGBA = rgba;
    params.isOutgoing = (context.isOutgoing || context.isLightText) ? true : false;
    params.renderVersion = AIR_RICHTEXT_RENDER_VERSION;

    char buf[AIR_CACHE_KEY_BUF_SIZE];
    if (!air_richtext_build_cache_key(&params, buf, sizeof(buf))) {
        return nil;
    }
    return [NSString stringWithFormat:@"rt|%d|%s", context.isLightText ? 1 : 0, buf];
}

- (NSAttributedString *)renderedAttributedStringForKey:(NSString *)key {
    if (!key || key.length == 0) {
        return nil;
    }
    NSAttributedString *cached = [_renderedCache objectForKey:key];
    pthread_mutex_lock(&_statsLock);
    if (cached) {
        _stats.renderedHits++;
    } else {
        _stats.renderedMisses++;
    }
    pthread_mutex_unlock(&_statsLock);
    return cached;
}

- (void)setRenderedAttributedString:(NSAttributedString *)attributedString
                             forKey:(NSString *)key
                               cost:(NSUInteger)cost {
    if (!key || key.length == 0 || !attributedString || attributedString.length == 0) {
        return;
    }
    NSAttributedString *immutableCopy = [attributedString copy];
    if (!immutableCopy) {
        return;
    }
    NSUInteger effectiveCost = (cost > 0)
        ? cost
        : (NSUInteger)air_richtext_estimate_cost(immutableCopy.length, 0);
    [_renderedCache setObject:immutableCopy forKey:key cost:effectiveCost];
}

#pragma mark - Tier 2: Immutable Vector Math Layout Cache

- (NSString *)mathCacheKeyForLatex:(NSString *)latex
                       displayMode:(AirMathDisplayMode)displayMode
                          fontSize:(CGFloat)fontSize
                         textColor:(UIColor *)textColor
                          maxWidth:(CGFloat)maxWidth {
    if (!latex || latex.length == 0) {
        return nil;
    }
    NSData *utf8Data = [latex dataUsingEncoding:NSUTF8StringEncoding];
    if (!utf8Data || utf8Data.length == 0) {
        return nil;
    }

    CGFloat effectiveSize = (fontSize > 0.0f) ? fontSize : 16.0f;
    CGFloat effectiveWidth = (maxWidth > 0.0f) ? maxWidth : AIR_MATH_DEFAULT_MAX_WIDTH;
    uint32_t rgba = AirPackColorRGBA(textColor, NO);

    AirCacheKeyParams params;
    memset(&params, 0, sizeof(params));
    params.content = (const char *)utf8Data.bytes;
    params.contentLen = utf8Data.length;
    params.fontName = AIR_MATH_DEFAULT_FONT_NAME;
    params.fontSize = (double)effectiveSize;
    params.contentKind = 2;
    params.mathMode = displayMode;
    params.maxWidth = (double)effectiveWidth;
    params.textColorRGBA = rgba;
    params.isOutgoing = false;
    params.renderVersion = AIR_RICHTEXT_RENDER_VERSION;

    char buf[AIR_CACHE_KEY_BUF_SIZE];
    if (!air_richtext_build_cache_key(&params, buf, sizeof(buf))) {
        return nil;
    }
    return [NSString stringWithFormat:@"math|%s", buf];
}

- (AirMathLayoutResult *)mathLayoutResultForKey:(NSString *)key {
    if (!key || key.length == 0) {
        return nil;
    }
    AirMathLayoutResult *cached = [_mathCache objectForKey:key];
    pthread_mutex_lock(&_statsLock);
    if (cached) {
        _stats.mathHits++;
    } else {
        _stats.mathMisses++;
    }
    pthread_mutex_unlock(&_statsLock);
    return cached;
}

- (void)setMathLayoutResult:(AirMathLayoutResult *)result forKey:(NSString *)key {
    if (!key || key.length == 0 || !result || !result.succeeded) {
        return;
    }
    /* Never cache a result whose display lacks valid vector geometry */
    if (!result.display || !air_math_metrics_are_valid((double)result.width,
                                                       (double)result.ascent,
                                                       (double)result.descent,
                                                       (double)result.height)) {
        return;
    }
    NSUInteger cost = 3072u + (NSUInteger)(result.sourceLatex.length * 16u);
    [_mathCache setObject:result forKey:key cost:cost];
}

#pragma mark - Tier 3: Markdown Intermediate Parse Cache

- (NSString *)markdownCacheKeyForText:(NSString *)rawText {
    if (!rawText || rawText.length == 0) {
        return nil;
    }
    NSData *utf8Data = [rawText dataUsingEncoding:NSUTF8StringEncoding];
    if (!utf8Data || utf8Data.length == 0) {
        return nil;
    }
    char hex[AIR_CACHE_KEY_HEX_LEN + 1];
    air_richtext_hash_hex(utf8Data.bytes, utf8Data.length, hex);
    return [NSString stringWithFormat:@"md|v%u|%lu|%s",
            AIR_RICHTEXT_RENDER_VERSION,
            (unsigned long)rawText.length,
            hex];
}

- (id)markdownIntermediateForKey:(NSString *)key {
    if (!key || key.length == 0) {
        return nil;
    }
    id cached = [_markdownCache objectForKey:key];
    pthread_mutex_lock(&_statsLock);
    if (cached) {
        _stats.markdownHits++;
    } else {
        _stats.markdownMisses++;
    }
    pthread_mutex_unlock(&_statsLock);
    return cached;
}

- (void)setMarkdownIntermediate:(id)obj forKey:(NSString *)key cost:(NSUInteger)cost {
    if (!key || key.length == 0 || !obj) {
        return;
    }
    NSUInteger effectiveCost = (cost > 0) ? cost : 512u;
    [_markdownCache setObject:obj forKey:key cost:effectiveCost];
}

#pragma mark - Management & Diagnostics

- (void)purgeAll {
    [_renderedCache removeAllObjects];
    [_mathCache removeAllObjects];
    [_markdownCache removeAllObjects];

    pthread_mutex_lock(&_statsLock);
    _manualPurges++;
    NSUInteger purges = _manualPurges;
    NSUInteger rEvict = _renderedEvictions;
    NSUInteger mEvict = _mathEvictions;
    NSUInteger mdEvict = _markdownEvictions;
    pthread_mutex_unlock(&_statsLock);

    AirRichTextDiagLog(AIR_LOG_TAG_MATH_CACHE,
                       @"Purged all 3 cache tiers (manualPurges=%lu evictions=r:%lu/m:%lu/md:%lu)",
                       (unsigned long)purges,
                       (unsigned long)rEvict,
                       (unsigned long)mEvict,
                       (unsigned long)mdEvict);
}

- (AirRichTextCacheStats)snapshotStats {
    pthread_mutex_lock(&_statsLock);
    AirRichTextCacheStats copy = _stats;
    pthread_mutex_unlock(&_statsLock);
    return copy;
}

@end
