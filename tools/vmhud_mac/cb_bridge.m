// cb_bridge.m - Local CoreBluetooth loopback bridge dylib for Mac Catalyst (PlayCover)
// Build: clang -target arm64-apple-ios14.0-macabi ... -fobjc-arc -shared -framework Foundation -framework CoreBluetooth

#import <Foundation/Foundation.h>
#import <CoreBluetooth/CoreBluetooth.h>
#import <objc/message.h>
#import <objc/runtime.h>
#import <arpa/inet.h>
#import <errno.h>
#import <netinet/in.h>
#import <pthread.h>
#import <sys/socket.h>
#import <unistd.h>

#define VMLOG(fmt, ...) fprintf(stderr, "[vm_cb_bridge] " fmt "\n", ##__VA_ARGS__)

// MARK: - Fake GATT objects

@interface VMFakeService : CBMutableService
@property (weak, nonatomic) CBPeripheral *vm_peripheral;
@end

@implementation VMFakeService
- (CBPeripheral *)peripheral { return self.vm_peripheral; }
- (NSArray<CBService *> *)includedServices { return @[]; }
@end

@interface VMFakeCharacteristic : CBMutableCharacteristic
@property (weak, nonatomic) CBService *vm_service;
@property (atomic) BOOL vm_isNotifying;
@property (atomic, strong, nullable) NSData *vm_value;
@end

@implementation VMFakeCharacteristic
- (CBService *)service { return self.vm_service; }
- (BOOL)isNotifying { return self.vm_isNotifying; }
- (NSData *)value { return self.vm_value; }
- (NSArray<CBDescriptor *> *)descriptors { return @[]; }
@end

// MARK: - Central manager per-instance state

@interface VMCentralState : NSObject
@property (weak, nonatomic) id<CBCentralManagerDelegate> delegate;
@property (strong, nonatomic) dispatch_queue_t queue;
@property (atomic) BOOL isScanning;
@property (strong, nonatomic, nullable) dispatch_source_t scanTimer;
@end

@implementation VMCentralState
- (void)dealloc {
    if (_scanTimer) {
        dispatch_source_cancel(_scanTimer);
        _scanTimer = nil;
    }
}
@end

// MARK: - Global bridge state

static const void *kVMCentralStateKey = &kVMCentralStateKey;

static uint16_t gBridgePort = 47655;
static NSString *gDeviceName = nil;
static NSUUID *gPeripheralUUID = nil;

static CBPeripheral *gFakePeripheral = nil;
static CBPeripheralState gPeripheralState = CBPeripheralStateDisconnected;
static __weak id<CBPeripheralDelegate> gPeripheralDelegate = nil;

static VMFakeService *gSvcFFE0 = nil;
static VMFakeService *gSvcFFF0 = nil;
static VMFakeService *gSvcFFFF = nil;
static VMFakeCharacteristic *gChFFE1 = nil;
static VMFakeCharacteristic *gChFFE2 = nil;
static VMFakeCharacteristic *gChFFF1 = nil;
static VMFakeCharacteristic *gChFFF2 = nil;
static VMFakeCharacteristic *gCh1234 = nil;
static VMFakeCharacteristic *gCh9ABC = nil;

static __weak CBCentralManager *gActiveCentral = nil;
static dispatch_queue_t gActiveQueue = nil;

static pthread_mutex_t gStateMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t gSocketMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t gWriteMutex = PTHREAD_MUTEX_INITIALIZER;
static int gSocketFD = -1;
static uint64_t gSocketGen = 0;

// Original IMPs for CBCentralManager
static void (*orig_connectPeripheralOptions)(id, SEL, CBPeripheral *, NSDictionary *) = NULL;
static void (*orig_cancelPeripheralConnection)(id, SEL, CBPeripheral *) = NULL;

// MARK: - Helpers

static uint16_t vm_readEnvPort(void) {
    const char *env = getenv("VMHUD_PORT");
    if (env && env[0] != '\0') {
        char *end = NULL;
        long v = strtol(env, &end, 10);
        if (end != env && *end == '\0' && v > 0 && v <= 65535) {
            return (uint16_t)v;
        }
    }
    return 47655;
}

static NSString *vm_readEnvName(void) {
    const char *env = getenv("VMHUD_NAME");
    if (env && env[0] != '\0') {
        NSString *s = [NSString stringWithUTF8String:env];
        if (s.length > 0) return s;
    }
    return @"VIETMAP_S2_HUD";
}

static dispatch_queue_t vm_activeQueue(void) {
    pthread_mutex_lock(&gStateMutex);
    dispatch_queue_t q = gActiveQueue;
    pthread_mutex_unlock(&gStateMutex);
    return q ?: dispatch_get_main_queue();
}

static id<CBPeripheralDelegate> vm_getPeripheralDelegate(void) {
    pthread_mutex_lock(&gStateMutex);
    id<CBPeripheralDelegate> d = gPeripheralDelegate;
    pthread_mutex_unlock(&gStateMutex);
    return d;
}

static void vm_setPeripheralDelegate(id<CBPeripheralDelegate> d) {
    pthread_mutex_lock(&gStateMutex);
    gPeripheralDelegate = d;
    pthread_mutex_unlock(&gStateMutex);
}

static CBPeripheralState vm_getPeripheralState(void) {
    pthread_mutex_lock(&gStateMutex);
    CBPeripheralState s = gPeripheralState;
    pthread_mutex_unlock(&gStateMutex);
    return s;
}

static void vm_setPeripheralState(CBPeripheralState s) {
    pthread_mutex_lock(&gStateMutex);
    gPeripheralState = s;
    pthread_mutex_unlock(&gStateMutex);
}

static VMFakeCharacteristic *vm_characteristicForUUID16(uint16_t uuid16) {
    switch (uuid16) {
        case 0xFFE1: return gChFFE1;
        case 0xFFE2: return gChFFE2;
        case 0xFFF1: return gChFFF1;
        case 0xFFF2: return gChFFF2;
        case 0x1234: return gCh1234;
        case 0x9ABC: return gCh9ABC;
        default: return nil;
    }
}

static BOOL vm_extractUUID16(CBUUID *uuid, uint8_t out[2]) {
    NSData *d = uuid.data;
    if (d.length == 2) {
        const uint8_t *b = (const uint8_t *)d.bytes;
        out[0] = b[0];
        out[1] = b[1];
        return YES;
    }
    if (d.length == 16) {
        const uint8_t *b = (const uint8_t *)d.bytes;
        out[0] = b[2];
        out[1] = b[3];
        return YES;
    }
    return NO;
}

static BOOL vm_writeAll(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return NO;
        }
        if (n == 0) return NO;
        off += (size_t)n;
    }
    return YES;
}

static BOOL vm_readExact(int fd, uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = recv(fd, buf + off, len - off, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return NO;
        }
        if (n == 0) return NO;
        off += (size_t)n;
    }
    return YES;
}

static void vm_closeSocketLocked(void) {
    if (gSocketFD >= 0) {
        shutdown(gSocketFD, SHUT_RDWR);
        close(gSocketFD);
        gSocketFD = -1;
    }
    gSocketGen++;
}

static void vm_readerLoop(int fd, uint64_t gen, CBCentralManager *central, dispatch_queue_t queue) {
    uint8_t hdr[2];
    uint8_t body[4096];
    while (vm_readExact(fd, hdr, 2)) {
        uint16_t len = ((uint16_t)hdr[0] << 8) | (uint16_t)hdr[1];
        if (len < 2 || len > 4096) {
            VMLOG("invalid frame len=%u", len);
            break;
        }
        if (!vm_readExact(fd, body, len)) {
            break;
        }
        uint16_t uuid16 = ((uint16_t)body[0] << 8) | (uint16_t)body[1];
        NSData *payload = [NSData dataWithBytes:body + 2 length:(NSUInteger)(len - 2)];
        VMFakeCharacteristic *ch = vm_characteristicForUUID16(uuid16);
        if (ch) {
            dispatch_async(queue, ^{
                ch.vm_value = payload;
                id<CBPeripheralDelegate> pd = vm_getPeripheralDelegate();
                if ([pd respondsToSelector:@selector(peripheral:didUpdateValueForCharacteristic:error:)]) {
                    [pd peripheral:gFakePeripheral didUpdateValueForCharacteristic:ch error:nil];
                }
            });
        }
    }

    BOOL unexpectedDisconnect = NO;
    pthread_mutex_lock(&gSocketMutex);
    if (gSocketGen == gen && gSocketFD == fd) {
        close(fd);
        gSocketFD = -1;
        gSocketGen++;
        unexpectedDisconnect = YES;
    }
    pthread_mutex_unlock(&gSocketMutex);

    if (unexpectedDisconnect) {
        VMLOG("TCP disconnected by peer");
        dispatch_async(queue, ^{
            vm_setPeripheralState(CBPeripheralStateDisconnected);
            VMCentralState *st = central ? objc_getAssociatedObject(central, kVMCentralStateKey) : nil;
            id<CBCentralManagerDelegate> cd = st.delegate;
            if (central && [cd respondsToSelector:@selector(centralManager:didDisconnectPeripheral:error:)]) {
                [cd centralManager:central didDisconnectPeripheral:gFakePeripheral error:nil];
            }
        });
    }
}

// MARK: - VMFakePeripheral dynamic class methods

static NSString *fp_name(id self, SEL _cmd) { return gDeviceName; }
static NSUUID *fp_identifier(id self, SEL _cmd) { return gPeripheralUUID; }
static CBPeripheralState fp_state(id self, SEL _cmd) { return vm_getPeripheralState(); }
static id<CBPeripheralDelegate> fp_delegate(id self, SEL _cmd) { return vm_getPeripheralDelegate(); }
static void fp_setDelegate(id self, SEL _cmd, id<CBPeripheralDelegate> d) { vm_setPeripheralDelegate(d); }
static NSArray<CBService *> *fp_services(id self, SEL _cmd) { return @[gSvcFFE0, gSvcFFF0, gSvcFFFF]; }

static void fp_discoverServices(id self, SEL _cmd, NSArray<CBUUID *> *serviceUUIDs) {
    dispatch_async(vm_activeQueue(), ^{
        id<CBPeripheralDelegate> pd = vm_getPeripheralDelegate();
        if ([pd respondsToSelector:@selector(peripheral:didDiscoverServices:)]) {
            [pd peripheral:self didDiscoverServices:nil];
        }
    });
}

static void fp_discoverIncludedServices(id self, SEL _cmd, NSArray<CBUUID *> *includedServiceUUIDs, CBService *service) {
    dispatch_async(vm_activeQueue(), ^{
        id<CBPeripheralDelegate> pd = vm_getPeripheralDelegate();
        if ([pd respondsToSelector:@selector(peripheral:didDiscoverIncludedServicesForService:error:)]) {
            [pd peripheral:self didDiscoverIncludedServicesForService:service error:nil];
        }
    });
}

static void fp_discoverCharacteristics(id self, SEL _cmd, NSArray<CBUUID *> *charUUIDs, CBService *service) {
    dispatch_async(vm_activeQueue(), ^{
        id<CBPeripheralDelegate> pd = vm_getPeripheralDelegate();
        if ([pd respondsToSelector:@selector(peripheral:didDiscoverCharacteristicsForService:error:)]) {
            [pd peripheral:self didDiscoverCharacteristicsForService:service error:nil];
        }
    });
}

static void fp_discoverDescriptors(id self, SEL _cmd, CBCharacteristic *characteristic) {
    dispatch_async(vm_activeQueue(), ^{
        id<CBPeripheralDelegate> pd = vm_getPeripheralDelegate();
        if ([pd respondsToSelector:@selector(peripheral:didDiscoverDescriptorsForCharacteristic:error:)]) {
            [pd peripheral:self didDiscoverDescriptorsForCharacteristic:characteristic error:nil];
        }
    });
}

static void fp_setNotifyValue(id self, SEL _cmd, BOOL enabled, CBCharacteristic *characteristic) {
    if ([characteristic isKindOfClass:[VMFakeCharacteristic class]]) {
        ((VMFakeCharacteristic *)characteristic).vm_isNotifying = enabled;
    }
    dispatch_async(vm_activeQueue(), ^{
        id<CBPeripheralDelegate> pd = vm_getPeripheralDelegate();
        if ([pd respondsToSelector:@selector(peripheral:didUpdateNotificationStateForCharacteristic:error:)]) {
            [pd peripheral:self didUpdateNotificationStateForCharacteristic:characteristic error:nil];
        }
    });
}

static void fp_writeValue(id self, SEL _cmd, NSData *data, CBCharacteristic *characteristic, CBCharacteristicWriteType type) {
    uint8_t uuidBytes[2] = {0xFF, 0xF2};
    vm_extractUUID16(characteristic.UUID, uuidBytes);

    if (data.length <= 4094) {
        uint16_t len = (uint16_t)(2 + data.length);
        uint8_t pkt[4098];
        pkt[0] = (uint8_t)(len >> 8);
        pkt[1] = (uint8_t)(len & 0xFF);
        pkt[2] = uuidBytes[0];
        pkt[3] = uuidBytes[1];
        if (data.length > 0) {
            memcpy(pkt + 4, data.bytes, data.length);
        }

        pthread_mutex_lock(&gWriteMutex);
        pthread_mutex_lock(&gSocketMutex);
        int fd = gSocketFD;
        pthread_mutex_unlock(&gSocketMutex);
        if (fd >= 0) {
            if (!vm_writeAll(fd, pkt, 2 + (size_t)len)) {
                VMLOG("writeValue send failed errno=%d", errno);
            }
        } else {
            VMLOG("writeValue dropped: socket not connected");
        }
        pthread_mutex_unlock(&gWriteMutex);
    } else {
        VMLOG("writeValue payload too large: %lu", (unsigned long)data.length);
    }

    if (type == CBCharacteristicWriteWithResponse) {
        dispatch_async(vm_activeQueue(), ^{
            id<CBPeripheralDelegate> pd = vm_getPeripheralDelegate();
            if ([pd respondsToSelector:@selector(peripheral:didWriteValueForCharacteristic:error:)]) {
                [pd peripheral:self didWriteValueForCharacteristic:characteristic error:nil];
            }
        });
    }
}

static void fp_readValue(id self, SEL _cmd, CBCharacteristic *characteristic) {
    dispatch_async(vm_activeQueue(), ^{
        id<CBPeripheralDelegate> pd = vm_getPeripheralDelegate();
        if ([pd respondsToSelector:@selector(peripheral:didUpdateValueForCharacteristic:error:)]) {
            [pd peripheral:self didUpdateValueForCharacteristic:characteristic error:nil];
        }
    });
}

static void fp_readRSSI(id self, SEL _cmd) {
    dispatch_async(vm_activeQueue(), ^{
        id<CBPeripheralDelegate> pd = vm_getPeripheralDelegate();
        if ([pd respondsToSelector:@selector(peripheral:didReadRSSI:error:)]) {
            [pd peripheral:self didReadRSSI:@(-42) error:nil];
        }
    });
}

static NSUInteger fp_maxWriteLen(id self, SEL _cmd, CBCharacteristicWriteType type) { return 185; }
static BOOL fp_canSendWriteWithoutResponse(id self, SEL _cmd) { return YES; }
static BOOL fp_ancsAuthorized(id self, SEL _cmd) { return YES; }

static BOOL fp_isEqual(id self, SEL _cmd, id other) {
    if (self == other) return YES;
    if ([other isKindOfClass:[CBPeripheral class]]) {
        return [gPeripheralUUID isEqual:((CBPeripheral *)other).identifier];
    }
    return NO;
}

static NSUInteger fp_hash(id self, SEL _cmd) { return [gPeripheralUUID hash]; }
static NSString *fp_description(id self, SEL _cmd) {
    return [NSString stringWithFormat:@"<VMFakePeripheral: %p name=%@ id=%@ state=%ld>",
            self, gDeviceName, gPeripheralUUID.UUIDString, (long)vm_getPeripheralState()];
}
static void fp_dealloc(id self, SEL _cmd) {}

static void vm_addMethod(Class cls, SEL sel, IMP imp, const char *types) {
    class_addMethod(cls, sel, imp, types);
}

static void vm_setupFakePeripheralAndGATT(void) {
    gBridgePort = vm_readEnvPort();
    gDeviceName = vm_readEnvName();
    gPeripheralUUID = [[NSUUID alloc] initWithUUIDString:@"A55A37C3-0000-0000-0000-564945544D41"];

    Class cls = objc_allocateClassPair([CBPeripheral class], "VMFakePeripheral", 0);
    if (!cls) {
        cls = objc_getClass("VMFakePeripheral");
    } else {
        char stateEnc[16], boolEnc[16], writeEnc[16], maxLenEnc[16], hashEnc[16], eqEnc[16];
        snprintf(stateEnc, sizeof(stateEnc), "%s@:", @encode(CBPeripheralState));
        snprintf(boolEnc, sizeof(boolEnc), "%s@:", @encode(BOOL));
        snprintf(writeEnc, sizeof(writeEnc), "v@:@@%s", @encode(CBCharacteristicWriteType));
        snprintf(maxLenEnc, sizeof(maxLenEnc), "%s@:%s", @encode(NSUInteger), @encode(CBCharacteristicWriteType));
        snprintf(hashEnc, sizeof(hashEnc), "%s@:", @encode(NSUInteger));
        snprintf(eqEnc, sizeof(eqEnc), "%s@:@", @encode(BOOL));

        char setNotifyEnc[16];
        snprintf(setNotifyEnc, sizeof(setNotifyEnc), "v@:%s@", @encode(BOOL));

        vm_addMethod(cls, @selector(name), (IMP)fp_name, "@@:");
        vm_addMethod(cls, @selector(identifier), (IMP)fp_identifier, "@@:");
        vm_addMethod(cls, @selector(state), (IMP)fp_state, stateEnc);
        vm_addMethod(cls, @selector(delegate), (IMP)fp_delegate, "@@:");
        vm_addMethod(cls, @selector(setDelegate:), (IMP)fp_setDelegate, "v@:@");
        vm_addMethod(cls, @selector(services), (IMP)fp_services, "@@:");
        vm_addMethod(cls, @selector(discoverServices:), (IMP)fp_discoverServices, "v@:@");
        vm_addMethod(cls, @selector(discoverIncludedServices:forService:), (IMP)fp_discoverIncludedServices, "v@:@@");
        vm_addMethod(cls, @selector(discoverCharacteristics:forService:), (IMP)fp_discoverCharacteristics, "v@:@@");
        vm_addMethod(cls, @selector(discoverDescriptorsForCharacteristic:), (IMP)fp_discoverDescriptors, "v@:@");
        vm_addMethod(cls, @selector(setNotifyValue:forCharacteristic:), (IMP)fp_setNotifyValue, setNotifyEnc);
        vm_addMethod(cls, @selector(writeValue:forCharacteristic:type:), (IMP)fp_writeValue, writeEnc);
        vm_addMethod(cls, @selector(readValueForCharacteristic:), (IMP)fp_readValue, "v@:@");
        vm_addMethod(cls, @selector(readRSSI), (IMP)fp_readRSSI, "v@:");
        vm_addMethod(cls, @selector(maximumWriteValueLengthForType:), (IMP)fp_maxWriteLen, maxLenEnc);
        vm_addMethod(cls, @selector(canSendWriteWithoutResponse), (IMP)fp_canSendWriteWithoutResponse, boolEnc);
        vm_addMethod(cls, @selector(ancsAuthorized), (IMP)fp_ancsAuthorized, boolEnc);
        vm_addMethod(cls, @selector(isEqual:), (IMP)fp_isEqual, eqEnc);
        vm_addMethod(cls, @selector(hash), (IMP)fp_hash, hashEnc);
        vm_addMethod(cls, @selector(description), (IMP)fp_description, "@@:");
        vm_addMethod(cls, sel_registerName("dealloc"), (IMP)fp_dealloc, "v@:");
        objc_registerClassPair(cls);
    }

    id inst = class_createInstance(cls, 0);
    CFRetain((__bridge CFTypeRef)inst);
    gFakePeripheral = (CBPeripheral *)inst;

    CBCharacteristicProperties props = CBCharacteristicPropertyRead |
                                       CBCharacteristicPropertyWrite |
                                       CBCharacteristicPropertyWriteWithoutResponse |
                                       CBCharacteristicPropertyNotify;
    CBAttributePermissions perms = CBAttributePermissionsReadable | CBAttributePermissionsWriteable;

    gSvcFFE0 = [[VMFakeService alloc] initWithType:[CBUUID UUIDWithString:@"FFE0"] primary:YES];
    gSvcFFE0.vm_peripheral = gFakePeripheral;
    gChFFE1 = [[VMFakeCharacteristic alloc] initWithType:[CBUUID UUIDWithString:@"FFE1"] properties:props value:nil permissions:perms];
    gChFFE1.vm_service = gSvcFFE0;
    gChFFE2 = [[VMFakeCharacteristic alloc] initWithType:[CBUUID UUIDWithString:@"FFE2"] properties:props value:nil permissions:perms];
    gChFFE2.vm_service = gSvcFFE0;
    gSvcFFE0.characteristics = @[gChFFE1, gChFFE2];

    gSvcFFF0 = [[VMFakeService alloc] initWithType:[CBUUID UUIDWithString:@"FFF0"] primary:YES];
    gSvcFFF0.vm_peripheral = gFakePeripheral;
    gChFFF1 = [[VMFakeCharacteristic alloc] initWithType:[CBUUID UUIDWithString:@"FFF1"] properties:props value:nil permissions:perms];
    gChFFF1.vm_service = gSvcFFF0;
    gChFFF2 = [[VMFakeCharacteristic alloc] initWithType:[CBUUID UUIDWithString:@"FFF2"] properties:props value:nil permissions:perms];
    gChFFF2.vm_service = gSvcFFF0;
    gSvcFFF0.characteristics = @[gChFFF1, gChFFF2];

    gSvcFFFF = [[VMFakeService alloc] initWithType:[CBUUID UUIDWithString:@"FFFF"] primary:YES];
    gSvcFFFF.vm_peripheral = gFakePeripheral;
    gCh1234 = [[VMFakeCharacteristic alloc] initWithType:[CBUUID UUIDWithString:@"1234"] properties:props value:nil permissions:perms];
    gCh1234.vm_service = gSvcFFFF;
    gCh9ABC = [[VMFakeCharacteristic alloc] initWithType:[CBUUID UUIDWithString:@"9ABC"] properties:props value:nil permissions:perms];
    gCh9ABC.vm_service = gSvcFFFF;
    gSvcFFFF.characteristics = @[gCh1234, gCh9ABC];
}

// MARK: - CBCentralManager / CBManager swizzles

static VMCentralState *vm_stateForCentral(CBCentralManager *cm) {
    VMCentralState *st = objc_getAssociatedObject(cm, kVMCentralStateKey);
    if (!st) {
        st = [[VMCentralState alloc] init];
        st.queue = dispatch_get_main_queue();
        objc_setAssociatedObject(cm, kVMCentralStateKey, st, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return st;
}

static CBManagerState vm_cm_state(id self, SEL _cmd) {
    return CBManagerStatePoweredOn;
}

static CBManagerAuthorization vm_cbm_classAuthorization(id self, SEL _cmd) {
    return CBManagerAuthorizationAllowedAlways;
}

static CBManagerAuthorization vm_cbm_instAuthorization(id self, SEL _cmd) {
    return CBManagerAuthorizationAllowedAlways;
}

static id vm_cm_initWithDelegateQueueOptions(id self, SEL _cmd, id<CBCentralManagerDelegate> delegate, dispatch_queue_t queue, NSDictionary *options) {
    struct objc_super sup = { self, [NSObject class] };
    self = ((id (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, @selector(init));
    if (!self) return nil;

    dispatch_queue_t q = queue ?: dispatch_get_main_queue();
    VMCentralState *st = vm_stateForCentral(self);
    st.delegate = delegate;
    st.queue = q;

    dispatch_async(q, ^{
        id<CBCentralManagerDelegate> d = st.delegate;
        if ([d respondsToSelector:@selector(centralManagerDidUpdateState:)]) {
            [d centralManagerDidUpdateState:self];
        }
    });
    return self;
}

static id vm_cm_initWithDelegateQueue(id self, SEL _cmd, id<CBCentralManagerDelegate> delegate, dispatch_queue_t queue) {
    return [self initWithDelegate:delegate queue:queue options:nil];
}

static id vm_cm_init(id self, SEL _cmd) {
    return [self initWithDelegate:nil queue:nil options:nil];
}

static id<CBCentralManagerDelegate> vm_cm_delegate(id self, SEL _cmd) {
    return vm_stateForCentral(self).delegate;
}

static void vm_cm_setDelegate(id self, SEL _cmd, id<CBCentralManagerDelegate> delegate) {
    vm_stateForCentral(self).delegate = delegate;
}

static BOOL vm_cm_isScanning(id self, SEL _cmd) {
    return vm_stateForCentral(self).isScanning;
}

static void vm_emitDiscovery(CBCentralManager *cm, VMCentralState *st) {
    if (!cm || !st || !st.isScanning) return;
    id<CBCentralManagerDelegate> d = st.delegate;
    if ([d respondsToSelector:@selector(centralManager:didDiscoverPeripheral:advertisementData:RSSI:)]) {
        NSDictionary *adv = @{
            CBAdvertisementDataLocalNameKey: gDeviceName,
            CBAdvertisementDataServiceUUIDsKey: @[
                [CBUUID UUIDWithString:@"FFE0"],
                [CBUUID UUIDWithString:@"FFF0"],
                [CBUUID UUIDWithString:@"FFFF"]
            ],
            CBAdvertisementDataIsConnectable: @YES
        };
        [d centralManager:cm didDiscoverPeripheral:gFakePeripheral advertisementData:adv RSSI:@(-42)];
    }
}

static void vm_cm_scanForPeripherals(id self, SEL _cmd, NSArray<CBUUID *> *serviceUUIDs, NSDictionary *options) {
    VMCentralState *st = vm_stateForCentral(self);
    if (st.scanTimer) {
        dispatch_source_cancel(st.scanTimer);
        st.scanTimer = nil;
    }
    st.isScanning = YES;

    __weak CBCentralManager *weakCM = self;
    __weak VMCentralState *weakSt = st;
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, st.queue);
    dispatch_source_set_timer(timer,
                              dispatch_time(DISPATCH_TIME_NOW, (int64_t)(100 * NSEC_PER_MSEC)),
                              (uint64_t)(1000 * NSEC_PER_MSEC),
                              (uint64_t)(50 * NSEC_PER_MSEC));
    dispatch_source_set_event_handler(timer, ^{
        CBCentralManager *strongCM = weakCM;
        VMCentralState *strongSt = weakSt;
        if (!strongCM || !strongSt || !strongSt.isScanning) {
            dispatch_source_cancel(timer);
            return;
        }
        vm_emitDiscovery(strongCM, strongSt);
    });
    st.scanTimer = timer;
    dispatch_resume(timer);
}

static void vm_cm_stopScan(id self, SEL _cmd) {
    VMCentralState *st = vm_stateForCentral(self);
    st.isScanning = NO;
    if (st.scanTimer) {
        dispatch_source_cancel(st.scanTimer);
        st.scanTimer = nil;
    }
}

static NSArray<CBPeripheral *> *vm_cm_retrievePeripherals(id self, SEL _cmd, NSArray<NSUUID *> *identifiers) {
    for (NSUUID *u in identifiers) {
        if ([u isEqual:gPeripheralUUID]) {
            return @[gFakePeripheral];
        }
    }
    return @[];
}

static NSArray<CBPeripheral *> *vm_cm_retrieveConnected(id self, SEL _cmd, NSArray<CBUUID *> *serviceUUIDs) {
    if (vm_getPeripheralState() != CBPeripheralStateConnected) {
        return @[];
    }
    if (serviceUUIDs.count == 0) {
        return @[gFakePeripheral];
    }
    CBUUID *ffe0 = [CBUUID UUIDWithString:@"FFE0"];
    CBUUID *fff0 = [CBUUID UUIDWithString:@"FFF0"];
    CBUUID *ffff = [CBUUID UUIDWithString:@"FFFF"];
    for (CBUUID *u in serviceUUIDs) {
        if ([u isEqual:ffe0] || [u isEqual:fff0] || [u isEqual:ffff]) {
            return @[gFakePeripheral];
        }
    }
    return @[];
}

static void vm_cm_connectPeripheral(id self, SEL _cmd, CBPeripheral *peripheral, NSDictionary *options) {
    if (peripheral != gFakePeripheral && orig_connectPeripheralOptions) {
        orig_connectPeripheralOptions(self, _cmd, peripheral, options);
        return;
    }
    VMCentralState *st = vm_stateForCentral(self);
    pthread_mutex_lock(&gStateMutex);
    gActiveCentral = self;
    gActiveQueue = st.queue;
    pthread_mutex_unlock(&gStateMutex);

    vm_setPeripheralState(CBPeripheralStateConnecting);
    uint16_t port = gBridgePort;
    dispatch_queue_t q = st.queue;

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        int err = 0;
        if (fd < 0) {
            err = errno;
        } else {
            int yes = 1;
            setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes));

            struct sockaddr_in addr;
            memset(&addr, 0, sizeof(addr));
            addr.sin_len = sizeof(addr);
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            addr.sin_addr.s_addr = inet_addr("127.0.0.1");

            if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
                err = errno;
                close(fd);
                fd = -1;
            }
        }

        if (fd < 0) {
            VMLOG("connect 127.0.0.1:%u failed errno=%d", port, err);
            dispatch_async(q, ^{
                vm_setPeripheralState(CBPeripheralStateDisconnected);
                id<CBCentralManagerDelegate> d = st.delegate;
                if ([d respondsToSelector:@selector(centralManager:didFailToConnectPeripheral:error:)]) {
                    NSError *nsErr = [NSError errorWithDomain:NSPOSIXErrorDomain code:err userInfo:nil];
                    [d centralManager:self didFailToConnectPeripheral:gFakePeripheral error:nsErr];
                }
            });
            return;
        }

        pthread_mutex_lock(&gSocketMutex);
        vm_closeSocketLocked();
        gSocketFD = fd;
        uint64_t gen = ++gSocketGen;
        pthread_mutex_unlock(&gSocketMutex);

        VMLOG("connected 127.0.0.1:%u", port);
        dispatch_async(q, ^{
            vm_setPeripheralState(CBPeripheralStateConnected);
            id<CBCentralManagerDelegate> d = st.delegate;
            if ([d respondsToSelector:@selector(centralManager:didConnectPeripheral:)]) {
                [d centralManager:self didConnectPeripheral:gFakePeripheral];
            }
        });

        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            vm_readerLoop(fd, gen, self, q);
        });
    });
}

static void vm_cm_cancelConnection(id self, SEL _cmd, CBPeripheral *peripheral) {
    if (peripheral != gFakePeripheral && orig_cancelPeripheralConnection) {
        orig_cancelPeripheralConnection(self, _cmd, peripheral);
        return;
    }
    VMCentralState *st = vm_stateForCentral(self);
    pthread_mutex_lock(&gSocketMutex);
    vm_closeSocketLocked();
    pthread_mutex_unlock(&gSocketMutex);

    vm_setPeripheralState(CBPeripheralStateDisconnecting);
    dispatch_async(st.queue, ^{
        vm_setPeripheralState(CBPeripheralStateDisconnected);
        id<CBCentralManagerDelegate> d = st.delegate;
        if ([d respondsToSelector:@selector(centralManager:didDisconnectPeripheral:error:)]) {
            [d centralManager:self didDisconnectPeripheral:gFakePeripheral error:nil];
        }
    });
}

static IMP vm_replaceInstanceMethod(Class cls, SEL sel, IMP newIMP, const char *fallbackTypes) {
    Method m = class_getInstanceMethod(cls, sel);
    if (m) {
        const char *types = method_getTypeEncoding(m);
        if (!class_addMethod(cls, sel, newIMP, types)) {
            return method_setImplementation(m, newIMP);
        }
        return method_getImplementation(m);
    }
    class_addMethod(cls, sel, newIMP, fallbackTypes);
    return NULL;
}

static void vm_replaceClassMethod(Class cls, SEL sel, IMP newIMP, const char *fallbackTypes) {
    Class meta = object_getClass(cls);
    Method m = class_getClassMethod(cls, sel);
    if (m) {
        const char *types = method_getTypeEncoding(m);
        if (!class_addMethod(meta, sel, newIMP, types)) {
            method_setImplementation(m, newIMP);
        }
    } else {
        class_addMethod(meta, sel, newIMP, fallbackTypes);
    }
}

__attribute__((constructor))
static void vm_cb_bridge_init(void) {
    @autoreleasepool {
        vm_setupFakePeripheralAndGATT();

        Class cbm = [CBManager class];
        char authEnc[16];
        snprintf(authEnc, sizeof(authEnc), "%s@:", @encode(CBManagerAuthorization));
        vm_replaceClassMethod(cbm, @selector(authorization), (IMP)vm_cbm_classAuthorization, authEnc);
        vm_replaceInstanceMethod(cbm, @selector(authorization), (IMP)vm_cbm_instAuthorization, authEnc);

        Class cm = [CBCentralManager class];
        char stateEnc[16], boolEnc[16];
        snprintf(stateEnc, sizeof(stateEnc), "%s@:", @encode(CBManagerState));
        snprintf(boolEnc, sizeof(boolEnc), "%s@:", @encode(BOOL));

        vm_replaceClassMethod(cm, @selector(authorization), (IMP)vm_cbm_classAuthorization, authEnc);
        vm_replaceInstanceMethod(cm, @selector(authorization), (IMP)vm_cbm_instAuthorization, authEnc);

        vm_replaceInstanceMethod(cm, @selector(initWithDelegate:queue:options:), (IMP)vm_cm_initWithDelegateQueueOptions, "@@:@@@");
        vm_replaceInstanceMethod(cm, @selector(initWithDelegate:queue:), (IMP)vm_cm_initWithDelegateQueue, "@@:@@");
        vm_replaceInstanceMethod(cm, @selector(init), (IMP)vm_cm_init, "@@:");
        vm_replaceInstanceMethod(cm, @selector(initWithDelegate:queue:), (IMP)vm_cm_initWithDelegateQueue, "@@:@@");
        vm_replaceInstanceMethod(cm, @selector(init), (IMP)vm_cm_init, "@@:");
        vm_replaceInstanceMethod(cm, @selector(delegate), (IMP)vm_cm_delegate, "@@:");
        vm_replaceInstanceMethod(cm, @selector(setDelegate:), (IMP)vm_cm_setDelegate, "v@:@");
        vm_replaceInstanceMethod(cm, @selector(state), (IMP)vm_cm_state, stateEnc);
        vm_replaceInstanceMethod(cm, @selector(isScanning), (IMP)vm_cm_isScanning, boolEnc);
        vm_replaceInstanceMethod(cm, @selector(scanForPeripheralsWithServices:options:), (IMP)vm_cm_scanForPeripherals, "v@:@@");
        vm_replaceInstanceMethod(cm, @selector(stopScan), (IMP)vm_cm_stopScan, "v@:");
        vm_replaceInstanceMethod(cm, @selector(retrievePeripheralsWithIdentifiers:), (IMP)vm_cm_retrievePeripherals, "@@:@");
        vm_replaceInstanceMethod(cm, @selector(retrieveConnectedPeripheralsWithServices:), (IMP)vm_cm_retrieveConnected, "@@:@");
        orig_connectPeripheralOptions = (void (*)(id, SEL, CBPeripheral *, NSDictionary *))
            vm_replaceInstanceMethod(cm, @selector(connectPeripheral:options:), (IMP)vm_cm_connectPeripheral, "v@:@@");
        orig_cancelPeripheralConnection = (void (*)(id, SEL, CBPeripheral *))
            vm_replaceInstanceMethod(cm, @selector(cancelPeripheralConnection:), (IMP)vm_cm_cancelConnection, "v@:@");

        VMLOG("loaded (port=%u name=%s)", gBridgePort, gDeviceName.UTF8String);
    }
}
