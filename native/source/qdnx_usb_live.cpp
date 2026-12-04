// Private Switch bench instrument. No network, no SD writes, no control or
// file commands from the host. All usb:ds calls are confined to this thread.
#include "qdnx_usb_live.hpp"
#ifdef QDNX_SYNC_LAB
#include "qdnx_sync_lab.hpp"
#endif
#include <switch.h>
#include <atomic>
#include <cstring>

namespace qdnx::usbtrace {
namespace {
constexpr u8 reportDesc[]{0x06,0x61,0xff,0x09,0x31,0xa1,0x01,0x85,0x01,0x15,0x00,0x26,0xff,0x00,
    0x75,0x08,0x95,0x3f,0x09,0x32,0x81,0x02,0x95,0x3f,0x09,0x33,0xb1,0x02,
#ifdef QDNX_SYNC_LAB
    0x85,2,0x09,0x34,0xb1,0x02,0x85,3,0x09,0x35,0xb1,0x02,
    0x85,4,0x09,0x36,0xb1,0x02,0x85,5,0x09,0x37,0xb1,0x02,
#endif
    0xc0};
#ifdef QDNX_SYNC_LAB
constexpr char labSerial[]="QDNX-GLSYNC2";constexpr u16 labRevision=0x0103;
#else
constexpr char labSerial[]="QDNX-USB2";constexpr u16 labRevision=0x0101;
#endif
constexpr u8 hidDesc[]{9,0x21,0x11,0x01,0,1,0x22,sizeof(reportDesc),0};
constexpr u8 bos[]{5,15,22,0,2,7,16,2,2,0,0,0,10,16,3,0,14,0,3,0,0,0};
constexpr u64 millisecond=1000000;
alignas(4096) u8 control[4096],input[4096];
Mutex lock{};
Packet current=packet(0,0,0);
std::atomic_bool quit{false};
Thread worker{}; bool launched=false;
Packet latest(){mutexLock(&lock);auto result=current;mutexUnlock(&lock);return result;}

struct Device {
    UsbDsInterface* iface=nullptr; UsbDsEndpoint* ep=nullptr;
    bool service=false,enabled=false,pending=false;
    u32 urb=0,last=UINT32_MAX;
    ~Device(){
        if(ep && pending) usbDsEndpoint_Cancel(ep);
        if(enabled) usbDsDisable();
        if(ep) usbDsEndpoint_Close(ep);
        if(iface) usbDsInterface_Close(iface);
        if(service) usbDsExit();
    }
    bool open(){
        if(!hosversionAtLeast(5,0,0) || R_FAILED(usbDsInitialize()))return false;
        service=true;
        u16 lang=0x0409; u8 languages=0,name=0,maker=0,serial=0;
        if(R_FAILED(usbDsAddUsbLanguageStringDescriptor(&languages,&lang,1)) ||
           R_FAILED(usbDsAddUsbStringDescriptor(&maker,"QDNX Lab")) ||
           R_FAILED(usbDsAddUsbStringDescriptor(&name,ProductName)) ||
           R_FAILED(usbDsAddUsbStringDescriptor(&serial,labSerial)))return false;
        usb_device_descriptor dev{};dev.bLength=sizeof(dev);dev.bDescriptorType=USB_DT_DEVICE;
        dev.idVendor=Vendor;dev.idProduct=Product;dev.bcdDevice=labRevision;dev.bNumConfigurations=1;
        dev.iProduct=name;dev.iManufacturer=maker;dev.iSerialNumber=serial; // fixed lab tag, never a console ID
        for(auto speed:{UsbDeviceSpeed_Full,UsbDeviceSpeed_High,UsbDeviceSpeed_Super}){
            dev.bcdUSB=speed==UsbDeviceSpeed_Super ? 0x0300 : speed==UsbDeviceSpeed_High ? 0x0200 : 0x0110;
            dev.bMaxPacketSize0=speed==UsbDeviceSpeed_Super ? 9 : 64;
            if(R_FAILED(usbDsSetUsbDeviceDescriptor(speed,&dev)))return false;
        }
        if(R_FAILED(usbDsSetBinaryObjectStore(bos,sizeof(bos))) || R_FAILED(usbDsRegisterInterface(&iface)))return false;
        usb_interface_descriptor it{};it.bLength=sizeof(it);it.bDescriptorType=USB_DT_INTERFACE;
        it.bInterfaceNumber=iface->interface_index;it.bNumEndpoints=1;it.bInterfaceClass=USB_CLASS_HID;
        usb_endpoint_descriptor e{};e.bLength=sizeof(e);e.bDescriptorType=USB_DT_ENDPOINT;
        e.bEndpointAddress=0x81+it.bInterfaceNumber;e.bmAttributes=3;e.wMaxPacketSize=64;
        u8 companion[]{6,0x30,0,0,64,0};
        for(auto speed:{UsbDeviceSpeed_Full,UsbDeviceSpeed_High,UsbDeviceSpeed_Super}){
            const auto add=[&](const void* data,std::size_t n){return R_SUCCEEDED(usbDsInterface_AppendConfigurationData(iface,speed,data,n));};
            e.bInterval=speed==UsbDeviceSpeed_Full ? 16 : 8;
            if(!add(&it,sizeof(it)) || !add(hidDesc,sizeof(hidDesc)) || !add(&e,sizeof(e)) ||
               (speed==UsbDeviceSpeed_Super && !add(companion,sizeof(companion))))return false;
        }
        if(R_FAILED(usbDsInterface_RegisterEndpoint(iface,&ep,e.bEndpointAddress)) ||
           R_FAILED(usbDsInterface_EnableInterface(iface)) || R_FAILED(usbDsEnable()))return false;
        enabled=true;return true;
    }
    bool stage(ControlDirection direction,std::size_t n){
        const bool in=direction==ControlDirection::In;
        u32 id=0;
        // Keep even zero-length DMA on a valid aligned page for libnx's cache flush.
        if(R_FAILED(in ? usbDsInterface_CtrlInPostBufferAsync(iface,control,n,&id) :
                         usbDsInterface_CtrlOutPostBufferAsync(iface,control,n,&id)))return false;
        auto* done=in? &iface->CtrlInCompletionEvent : &iface->CtrlOutCompletionEvent;
        if(R_FAILED(eventWait(done,1200*millisecond)))return false;
        eventClear(done);
        UsbDsReportData report{};u32 sent=0;
        return R_SUCCEEDED(in ? usbDsInterface_GetCtrlInReportData(iface,&report) :
                                usbDsInterface_GetCtrlOutReportData(iface,&report)) &&
               R_SUCCEEDED(usbDsParseReportData(&report,id,nullptr,&sent)) && sent==n;
    }
    u8 idle=0,protocol=1;
    bool setup(){
        usb_control_setup q{};
        if(R_FAILED(usbDsInterface_GetSetupPacket(iface,&q,sizeof(q))))return true;
        auto transfer=[this](ControlDirection direction,std::size_t n){return stage(direction,n);};
        auto send=[&](const void* p,std::size_t len){
            auto n=std::min<std::size_t>(len,q.wLength);
            if(n)std::memcpy(control,p,n);
            return controlRead(n,transfer);
        };
        if(q.wIndex==iface->interface_index){
            if(q.bmRequestType==0x81 && q.bRequest==6){
                if(q.wValue==0x2200)return send(reportDesc,sizeof(reportDesc));
                if(q.wValue==0x2100)return send(hidDesc,sizeof(hidDesc));
            }
            if(q.bmRequestType==0xa1 && q.bRequest==1 && (q.wValue==0x0101 || q.wValue==0x0301)){
                auto sample=latest();return send(sample.data(),sample.size());
            }
#ifdef QDNX_SYNC_LAB
            if(q.bmRequestType==0xa1 && q.bRequest==1 && q.wValue>=0x0302 && q.wValue<=0x0305){
                auto sample=syncbench::feature(q.wValue&255);return send(sample.data(),sample.size());
            }
#endif
            if(q.bmRequestType==0xa1 && q.bRequest==2)return send(&idle,1);
            if(q.bmRequestType==0xa1 && q.bRequest==3)return send(&protocol,1);
            if(q.bmRequestType==0x21 && q.bRequest==10 && !q.wLength){idle=q.wValue>>8;return controlAck(transfer);}
            if(q.bmRequestType==0x21 && q.bRequest==11 && !q.wLength && q.wValue<=1){
                protocol=q.wValue;return controlAck(transfer);
            }
        }
        usbDsInterface_StallCtrl(iface);return true;
    }
    void interruptReport(){
        if(pending && R_SUCCEEDED(eventWait(&ep->CompletionEvent,0))){
            eventClear(&ep->CompletionEvent);UsbDsReportData r{};u32 n=0;
            if(R_SUCCEEDED(usbDsEndpoint_GetReportData(ep,&r))) {
                if(R_FAILED(usbDsParseReportData(&r,urb,nullptr,&n)) || n!=64)last=UINT32_MAX;
                pending=false;
            }
        }
        if(pending)return;
        const auto data=latest(); u32 seq=0;std::memcpy(&seq,data.data()+12,sizeof(seq));
        if(seq==last || R_FAILED(usbDsWaitReady(0)))return;
        std::memcpy(input,data.data(),data.size());
        if(R_SUCCEEDED(usbDsEndpoint_PostBufferAsync(ep,input,data.size(),&urb))) {pending=true;last=seq;}
    }
};
void run(void*){
    Device d;if(!d.open())return;
    while(!quit.load(std::memory_order_relaxed)){
        if(R_SUCCEEDED(eventWait(&d.iface->SetupEvent,25*millisecond))){
            eventClear(&d.iface->SetupEvent);if(!d.setup())break;
        }
        d.interruptReport();
    }
}
}
void start(){
    if(launched)return;
    quit=false;
    if(R_FAILED(threadCreate(&worker,run,nullptr,nullptr,32*1024,0x32,-2)))return;
    if(R_FAILED(threadStart(&worker))){threadClose(&worker);return;}
    launched=true;
}
void stop(){
    if(!launched)return;
    quit=true;threadWaitForExit(&worker);threadClose(&worker);launched=false;
}
void publish(const Packet& sample){
    // Losing a diagnostic sample is preferable to blocking a frame.
    if(launched && mutexTryLock(&lock)){current=sample;mutexUnlock(&lock);}
}
}
