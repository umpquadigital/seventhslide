#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "scene_frame_helpers.hpp"
#include "scene_object_helpers.hpp"
#include "test_wait.hpp"

#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/syphon_output.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QCoreApplication>
#include <QSize>
#include <QString>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#import <CoreFoundation/CoreFoundation.h>
#import <IOSurface/IOSurface.h>
#import <Syphon/SyphonClientBase.h>
#import <Syphon/SyphonMessaging.h>
#import <Syphon/SyphonPrivate.h>
#import <Syphon/SyphonServerDirectory.h>
#import <Syphon/SyphonSubclassing.h>

using seventhslide::render::OutputWindowHost;
using seventhslide::render::SyphonSink;
using seventhslide::test::nearly_rgb;

namespace {

/// Whether ``signal`` came, waited for without the event loop.
bool came(dispatch_semaphore_t signal)
{
    const std::int64_t longest = seventhslide::test::scaled(20000) * std::int64_t(NSEC_PER_MSEC);
    return dispatch_semaphore_wait(signal, dispatch_time(DISPATCH_TIME_NOW, longest)) == 0;
}

dispatch_semaphore_t reading_began;
dispatch_semaphore_t reading_may_end;
std::atomic<bool> read_until_let{false};

}  // namespace

/// A message whose receiver is still reading it until ``reading_may_end``.
@interface SlowMessage : NSString <NSSecureCoding>
@end

@implementation SlowMessage
+ (BOOL)supportsSecureCoding
{
    return YES;
}
- (Class)classForKeyedArchiver
{
    return [SlowMessage class];
}
- (NSUInteger)length
{
    return 1;
}
- (unichar)characterAtIndex:(NSUInteger)__unused index
{
    return 'x';
}
- (void)encodeWithCoder:(NSCoder*)__unused coder
{
}
- (instancetype)initWithCoder:(NSCoder*)__unused coder
{
    dispatch_semaphore_signal(reading_began);
    read_until_let = came(reading_may_end);
    return [super init];
}
@end

namespace {

/// ``name`` with this process's id: other tests' sources are on this Mac too.
QString unique(const char* name)
{
    return QStringLiteral("%1 %2").arg(QLatin1StringView(name)).arg(QCoreApplication::applicationPid());
}

/// ``wait_until``, with the main run loop run too: servers are announced on it.
template <class Done>
bool comes(Done&& done)
{
    return seventhslide::test::wait_until([&] {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0, false);
        return done();
    });
}

/// The source called ``name``, once there is one.
NSDictionary* announced(const QString& name)
{
    NSDictionary* server = nil;
    REQUIRE(comes([&] {
        server = [[SyphonServerDirectory sharedDirectory] serversMatchingName:name.toNSString()
                                                                      appName:nil]
                     .firstObject;
        return server != nil;
    }));
    return server;
}

/// A client of the source called ``name``, once there is one.
SyphonClientBase* connected(const QString& name)
{
    SyphonClientBase* client = [[SyphonClientBase alloc] initWithServerDescription:announced(name)
                                                                           options:nil
                                                                   newFrameHandler:nil];
    REQUIRE(client != nil);
    REQUIRE(comes([&] { return client.isValid; }));
    return client;
}

/// A ``size`` picture, its top half red at half strength over nothing.
seventhslide::scene::SharedSceneFrame half_red(QSize size)
{
    auto frame = seventhslide::test::plain_frame(seventhslide::scene::SceneMode::Song, size.width(),
                                                 size.height());
    seventhslide::scene::SceneObject shape;
    shape.object = seventhslide::test::placed(seventhslide::canvas::ObjectType::Shape, 0, 0,
                                              size.width(), size.height() / 2.0);
    shape.object->fill.color = "#80ff0000";
    frame.objects.push_back(shape);
    return seventhslide::scene::share_frame(frame);
}

/// What a client has: the size, and a pixel from the middle of each half. The
/// surface's first row is the picture's bottom one.
struct Seen {
    QSize size;
    QRgb top = 0;
    QRgb bottom = 0;
    bool padded = false;
};

Seen seen(SyphonClientBase* client)
{
    Seen out;
    IOSurfaceRef surface = [client newSurface];
    if (surface == nullptr) {
        return out;
    }
    if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, nullptr) == kIOReturnSuccess) {
        const auto width = IOSurfaceGetWidth(surface);
        const auto height = IOSurfaceGetHeight(surface);
        const auto stride = IOSurfaceGetBytesPerRow(surface);
        const auto* bytes = static_cast<const std::uint8_t*>(IOSurfaceGetBaseAddress(surface));
        const auto pixel = [&](std::size_t row) {
            return reinterpret_cast<const QRgb*>(bytes + row * stride)[width / 2];
        };
        out = {.size = QSize(int(width), int(height)),
               .top = pixel(height * 3 / 4),
               .bottom = pixel(height / 4),
               .padded = stride > width * 4};
        IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, nullptr);
    }
    CFRelease(surface);
    return out;
}

/// ``half_red`` keyed: red at full strength, its alpha beside it.
bool keyed(const Seen& s)
{
    return nearly_rgb(s.top, 255, 0, 0) && std::abs(qAlpha(s.top) - 128) <= 2 && s.bottom == 0;
}

/// ``half_red`` over black.
bool over_black(const Seen& s)
{
    return nearly_rgb(s.top, 128, 0, 0) && qAlpha(s.top) == 255 && s.bottom == qRgb(0, 0, 0);
}

}  // namespace

TEST_CASE("A Syphon client gets the picture the right way up, over black or with its alpha",
          "[render][syphon]")
{
    const QString name = unique("Picture");
    // Rows of 650 pixels are padded in the surface.
    const QSize size(650, 360);
    SyphonSink sink;
    REQUIRE(sink.start(name, size));
    sink.present(half_red(size));

    __weak SyphonClientBase* gone = nil;
    @autoreleasepool {
        SyphonClientBase* first = connected(name);
        gone = first;
        CHECK(comes([&] { return over_black(seen(first)); }));
        CHECK(seen(first).size == size);
        CHECK(seen(first).padded);

        sink.set_alpha_enabled(true);
        CHECK(comes([&] { return keyed(seen(first)); }));
    }

    // Nothing has changed since, and a process's clients share a connection,
    // so with the first gone this one is given the picture anew.
    REQUIRE(gone == nil);
    SyphonClientBase* client = connected(name);
    CHECK(comes([&] { return keyed(seen(client)); }));

    sink.set_alpha_enabled(false);
    CHECK(comes([&] { return over_black(seen(client)); }));

    const QSize larger(1280, 720);
    sink.present(half_red(larger));
    CHECK(comes([&] {
        const Seen now = seen(client);
        return now.size == larger && over_black(now);
    }));
}

TEST_CASE("A stopped Syphon source is gone for its clients, and can start again", "[render][syphon]")
{
    const QString name = unique("Restart");
    const QSize size(640, 360);
    SyphonSink sink;
    CHECK_FALSE(sink.start(QString(), size));
    CHECK(sink.last_error().contains(QStringLiteral("needs a source name")));

    REQUIRE(sink.start(name, size));
    sink.present(half_red(size));
    SyphonClientBase* client = connected(name);
    CHECK(comes([&] { return over_black(seen(client)); }));

    sink.stop();
    CHECK(comes([&] { return !client.isValid; }));
    CHECK(comes([&] {
        return [[SyphonServerDirectory sharedDirectory] serversMatchingName:name.toNSString() appName:nil]
                   .count
               == 0;
    }));

    REQUIRE(sink.start(name, size));
    SyphonClientBase* again = connected(name);
    CHECK(comes([&] { return over_black(seen(again)); }));
}

TEST_CASE("A Syphon source stops while a client's message is being read", "[render][syphon]")
{
    reading_began = dispatch_semaphore_create(0);
    reading_may_end = dispatch_semaphore_create(0);
    const auto sender_to = [](NSString* uuid) {
        return [[SyphonMessageSender alloc] initForName:uuid
                                               protocol:SyphonMessagingProtocolCFMessage
                                    invalidationHandler:nil];
    };
    // Syphon reads the messages of all a process's receivers one at a time, so
    // this one's is read once the source is done with the slow one.
    dispatch_semaphore_t next_was_read = dispatch_semaphore_create(0);
    NSString* next_uuid = NSUUID.UUID.UUIDString;
    SyphonMessageReceiver* next = [[SyphonMessageReceiver alloc]
           initForName:next_uuid
              protocol:SyphonMessagingProtocolCFMessage
        allowedClasses:[NSSet setWithObject:[NSString class]]
               handler:^(id, std::uint32_t) { dispatch_semaphore_signal(next_was_read); }];
    REQUIRE(next != nil);

    const QString name = unique("Busy");
    SyphonSink sink;
    REQUIRE(sink.start(name, QSize(640, 360)));
    SyphonMessageSender* client = sender_to(announced(name)[SyphonServerDescriptionUUIDKey]);
    [client send:[SlowMessage new] ofType:SyphonMessageTypeRemoveClientForInfo];
    REQUIRE(came(reading_began));
    sink.stop();
    dispatch_semaphore_signal(reading_may_end);

    SyphonMessageSender* other = sender_to(next_uuid);
    [other send:@"next" ofType:SyphonMessageTypeRemoveClientForInfo];
    CHECK(came(next_was_read));
    CHECK(read_until_let);
    [next invalidate];
}

TEST_CASE("A Syphon source ignores a client's message that holds no string", "[render][syphon]")
{
    // A keyed archive whose root is ``object``, a property list value.
    const auto archive_of = [](id object) {
        NSDictionary* archive = @{
            @"$version" : @100000,
            @"$archiver" : @"NSKeyedArchiver",
            @"$top" : @{@"root" : @{@"CF$UID" : @1}},
            @"$objects" : @[
                @"$null", object, @{@"$classname" : @"__NSCFString", @"$classes" : @[ @"NSString" ]}
            ]
        };
        return [NSPropertyListSerialization dataWithPropertyList:archive
                                                          format:NSPropertyListXMLFormat_v1_0
                                                         options:0
                                                           error:nil];
    };
    NSData* number = archive_of(@7);
    NSData* bytes = archive_of([NSData dataWithBytes:"x" length:1]);
    // Unarchiving a string of this private class throws.
    NSData* throws = archive_of(@{@"$class" : @{@"CF$UID" : @2}});

    const QString name = unique("Malformed");
    const QSize size(640, 360);
    SyphonSink sink;
    REQUIRE(sink.start(name, size));
    sink.present(half_red(size));

    // Sent past Syphon's own sender, which drops a message for a later one of its type.
    NSString* uuid = announced(name)[SyphonServerDescriptionUUIDKey];
    CFMessagePortRef port = CFMessagePortCreateRemote(nullptr, (__bridge CFStringRef)uuid);
    REQUIRE(port != nullptr);
    const CFTimeInterval longest = seventhslide::test::scaled(20000) / 1000.0;
    for (NSData* payload in @[ number, bytes, throws ]) {
        for (const SInt32 type : {SyphonMessageTypeAddClientForInfo, SyphonMessageTypeAddClientForFrames,
                                  SyphonMessageTypeRemoveClientForInfo,
                                  SyphonMessageTypeRemoveClientForFrames}) {
            CHECK(CFMessagePortSendRequest(port, type, (__bridge CFDataRef)payload, longest, 0, nullptr,
                                           nullptr)
                  == kCFMessagePortSuccess);
        }
    }
    CFRelease(port);

    // The source reads its messages in order, so it is done with those.
    SyphonClientBase* client = connected(name);
    CHECK(comes([&] { return over_black(seen(client)); }));
}

TEST_CASE("A live Syphon destination is renamed without losing its clients",
          "[render][syphon][destinations]")
{
    const QString name = unique("Before");
    const QString renamed = unique("After");
    OutputWindowHost host;
    const QString id = host.add_destination(QStringLiteral("out-main"), QStringLiteral("syphon"));
    REQUIRE_FALSE(id.isEmpty());
    REQUIRE(host.set_destination_source_name(id, name));
    REQUIRE(host.set_destination_enabled(id, true));
    SyphonClientBase* client = connected(name);

    REQUIRE(host.set_destination_source_name(id, renamed));
    CHECK(host.is_live(*host.registry().find(id)));
    CHECK(comes([&] {
        return QString::fromNSString(client.serverDescription[SyphonServerDescriptionNameKey]) == renamed;
    }));
    CHECK(client.isValid);
}
