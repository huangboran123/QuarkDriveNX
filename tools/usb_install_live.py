"""USB-only install of one side-by-side NRO; never replace or delete any object."""
import ctypes as ct
from ctypes import wintypes as wt
import hashlib
import os
from pathlib import Path
import sys
from contextlib import contextmanager

from package import verify
try:
    import comtypes
except ImportError:
    sys.path.insert(0,str(Path(__file__).resolve().parents[2]/".build-tools/quarkdrive-nx/usb-transfer/python-deps"))

from comtypes import GUID
from comtypes.client import CreateObject, GetModule


def module(file):
    return GetModule(os.path.join(os.environ["WINDIR"], "System32", file))


t = module("PortableDeviceTypes.dll")
a = module("PortableDeviceApi.dll")
OBJECT = GUID("{EF6B490D-5CD8-437A-AFFC-DA8B60EE4A3C}")
RESOURCE = a._tagpropertykey(GUID("{E81E79BE-34F0-41BF-B53F-F1A06AE87842}"), 0)
GENERIC = GUID("{0085E0A6-8D34-45D7-BC5C-447E59C73D48}")
UNSPECIFIED = GUID("{30000000-AE6C-4804-98BA-C57B46965FE7}")
NEW_DIR = "QuarkDriveNX-USB-Live2"
VERSION = "0.4.2-usb.2"
if "--sync-lab" in sys.argv[1:]:
    NEW_DIR = "QuarkDriveNX-GL-Sync2"
    VERSION = "0.4.3-sync.2"
elif "--gl-present" in sys.argv[1:]:
    NEW_DIR = "QuarkDriveNX-GL-Present"
    VERSION = "0.4.3-gl.1"
NEW_NAME = NEW_DIR + ".nro"
LOCAL = Path(__file__).resolve().parents[1]/"dist/borealis"/VERSION/NEW_NAME
free = ct.windll.ole32.CoTaskMemFree
free.argtypes = [ct.c_void_p]


def raw(obj, slot, sig, *args):
    ptr = ct.cast(obj, ct.c_void_p)
    vtable = ct.cast(ptr, ct.POINTER(ct.POINTER(ct.c_void_p))).contents
    result = ct.WINFUNCTYPE(ct.c_long, ct.c_void_p, *sig)(vtable[slot])(ptr, *args)
    if result < 0:
        raise OSError(f"WPD 操作 {slot} 失败：0x{result & 0xffffffff:08X}")
    return result


def method_slot(interface, name):
    return 3 + next(i for i, method in enumerate(interface._methods_) if method.name == name)


def single(items, desc, optional=False):
    if optional and not items:
        return None
    if len(items) != 1:
        raise RuntimeError(f"{desc} 不唯一（{len(items)} 项）")
    return items[0]


@contextmanager
def switch():
    manager = CreateObject(a.PortableDeviceManager, interface=a.IPortableDeviceManager)
    manager.RefreshDeviceList()
    count = wt.DWORD()
    n_sig = [ct.POINTER(ct.c_void_p), ct.POINTER(wt.DWORD)]
    raw(manager, 3, n_sig, None, ct.byref(count))
    if not 0 < count.value <= 256:
        raise RuntimeError("未检测到便携设备")
    ids = (ct.c_void_p * count.value)()
    raw(manager, 3, n_sig, ids, ct.byref(count))
    found = []
    try:
        for addr in ids[:count.value]:
            if not addr:
                continue
            dev_id = ct.wstring_at(addr)
            label = ct.create_unicode_buffer(256)
            chars = wt.DWORD(len(label))
            try:
                raw(manager, method_slot(a.IPortableDeviceManager, "GetDeviceFriendlyName"),
                    [ct.c_wchar_p, ct.c_wchar_p, ct.POINTER(wt.DWORD)],
                    dev_id, label, ct.byref(chars))
            except OSError:
                continue
            if label.value in ("Switch", "Nintendo Switch"):
                found.append(dev_id)
    finally:
        for addr in ids:
            if addr:
                free(addr)
    device = CreateObject(a.PortableDeviceFTM, interface=a.IPortableDevice)
    client = CreateObject(t.PortableDeviceValues, interface=a.IPortableDeviceValues)
    device.Open(single(found, "Switch MTP 设备"), client)
    try:
        yield device.Content()
    finally:
        device.Close()


class Storage:
    def __init__(self, content):
        self.content = content
        self.props = content.Properties()
        self.keys = CreateObject(t.PortableDeviceKeyCollection, interface=a.IPortableDeviceKeyCollection)
        self.name = a._tagpropertykey(OBJECT, 4)
        self.original = a._tagpropertykey(OBJECT, 12)
        for key in (self.name, self.original):
            self.keys.Add(ct.byref(key))

    def entries(self, parent):
        enum = self.content.EnumObjects(0, parent, None)
        for _ in range(8192):
            val = ct.c_void_p()
            count = wt.DWORD()
            raw(enum, 3, [wt.DWORD, ct.POINTER(ct.c_void_p), ct.POINTER(wt.DWORD)],
                1, ct.byref(val), ct.byref(count))
            if not count.value:
                return
            try:
                oid = ct.wstring_at(val)
            finally:
                free(val)
            values = self.props.GetValues(oid, self.keys)
            found = set()
            for key in (self.name, self.original):
                try:
                    found.add(values.GetStringValue(ct.byref(key)))
                except Exception:
                    pass
            yield oid, found
        raise RuntimeError("目录项超过安全枚举限制")

    def child(self, parent, name, optional=False):
        return single([oid for oid, names in self.entries(parent) if name in names], name, optional)

    def sd_card(self):
        # DBI and other MTP responders label the whole card differently.
        # No substring matching: reject Album, Contents, NAND and USB install.
        labels={"1: sd card","sd card","microsd card"}
        return single([oid for oid,names in self.entries("DEVICE")
                       if any(isinstance(n,str) and n.casefold() in labels for n in names)],"SD 卡")

    def matching_files(self, folder):
        # DBI/WPD can publish two handles for one freshly committed filename.
        # A duplicate is never an excuse to replace it: read and check each.
        return sorted({oid for oid,names in self.entries(folder) if NEW_NAME in names}) if folder else []

    def free_bytes(self, oid):
        key = a._tagpropertykey(GUID("{01A3057A-74D6-4E80-BEA7-DC4C212CE50A}"), 5)
        keys = CreateObject(t.PortableDeviceKeyCollection, interface=a.IPortableDeviceKeyCollection)
        keys.Add(ct.byref(key))
        return self.props.GetValues(oid, keys).GetUnsignedLargeIntegerValue(ct.byref(key))

    def digest(self, oid, maximum):
        resource = self.content.Transfer()
        optimal = wt.DWORD()
        _, stream = resource.GetStream(oid, ct.byref(RESOURCE), 0, ct.pointer(optimal))
        buf = ct.create_string_buffer(min(max(optimal.value, 4096), 1024 * 1024))
        received = 0
        h = hashlib.sha256()
        while True:
            n = wt.DWORD()
            raw(stream, 3, [ct.c_void_p, wt.DWORD, ct.POINTER(wt.DWORD)], buf, len(buf), ct.byref(n))
            if not n.value:
                break
            received += n.value
            if received > maximum:
                raise RuntimeError("回读超过预期大小")
            h.update(buf.raw[:n.value])
        return received, h.hexdigest()

    def write(self, parent, data):
        values = CreateObject(t.PortableDeviceValues, interface=a.IPortableDeviceValues)
        for idx, string in ((3, parent), (4, NEW_DIR), (12, NEW_NAME)):
            prop = a._tagpropertykey(OBJECT, idx)
            values.SetStringValue(ct.byref(prop), string)
        values.SetUnsignedLargeIntegerValue(ct.byref(a._tagpropertykey(OBJECT, 11)), len(data))
        values.SetGuidValue(ct.byref(a._tagpropertykey(OBJECT, 6)), ct.byref(UNSPECIFIED))
        values.SetGuidValue(ct.byref(a._tagpropertykey(OBJECT, 7)), ct.byref(GENERIC))
        optimum = wt.DWORD()
        cookie = ct.c_wchar_p()
        stream, _, _ = self.content.CreateObjectWithPropertiesAndData(values, ct.pointer(optimum), ct.pointer(cookie))
        chunk = min(max(optimum.value, 4096), 1024 * 1024)
        for offset in range(0, len(data), chunk):
            part = data[offset:offset + chunk]
            written = wt.DWORD()
            try:
                raw(stream, 4, [ct.c_void_p, wt.DWORD, ct.POINTER(wt.DWORD)],
                    ct.c_char_p(part), len(part), ct.byref(written))
            except OSError as exc:
                raise OSError(f"{exc}；在 {offset} bytes 处，单次写入 {len(part)} bytes") from None
            if written.value != len(part):
                raise OSError("WPD 仅写入部分数据，未提交文件")
        stream.Commit(0)

    def make_folder(self, parent):
        values = CreateObject(t.PortableDeviceValues, interface=a.IPortableDeviceValues)
        for idx, string in ((3, parent), (4, NEW_DIR), (12, NEW_DIR)):
            values.SetStringValue(ct.byref(a._tagpropertykey(OBJECT, idx)), string)
        for idx, guid in ((6, "{30010000-AE6C-4804-98BA-C57B46965FE7}"),
                          (7, "{27E2E392-A111-48E0-AB0C-E17705A05F85}")):
            values.SetGuidValue(ct.byref(a._tagpropertykey(OBJECT, idx)), ct.byref(GUID(guid)))
        oid = ct.c_void_p()
        raw(self.content, method_slot(a.IPortableDeviceContent, "CreateObjectWithPropertiesOnly"),
            [ct.c_void_p, ct.POINTER(ct.c_void_p)], ct.cast(values, ct.c_void_p), ct.byref(oid))
        if oid.value: free(oid)
        return self.child(parent, NEW_DIR)


def main():
    editions=[a for a in sys.argv[1:] if a in ("--sync-lab","--gl-present")]
    if len(editions)>1:raise SystemExit("一次只能指定一个独立版本")
    args=[a for a in sys.argv[1:] if a not in editions]
    if args not in (["--inspect"], ["--deploy"]):
        raise SystemExit("请指定 --inspect 或 --deploy")
    deploy = args[0] == "--deploy"
    if deploy:
        data=LOCAL.read_bytes()
        if verify(data)!=VERSION: raise ValueError("不是指定的 USB 诊断构建")
        sums={n:h for h,n in (l.split("  ",1) for l in
              LOCAL.with_name("SHA256SUMS.txt").read_text(encoding="utf-8").splitlines())}
        digest=hashlib.sha256(data).hexdigest()
        if sums.get(NEW_NAME)!=digest: raise ValueError("本地包校验失败，不写卡")
    with switch() as content:
        sd=Storage(content)
        card=sd.sd_card()
        apps=sd.child(card,"switch")
        folder=sd.child(apps,NEW_DIR,optional=True)
        objects=sd.matching_files(folder)
        print(f"已识别 SD 卡/switch；独立目录存在={bool(folder)}；独立 NRO 存在={bool(objects)}",flush=True)
        if not deploy:return
        if not objects:
            try: space=sd.free_bytes(card)
            except Exception: space=None
            if space is not None and space<len(data):raise IOError("SD 容量不足，未写入")
            if not folder:folder=sd.make_folder(apps)
            sd.write(folder,data)
    # Some DBI versions keep a stream busy until the WPD session closes.
    # Resolve paths again on each open: MTP object IDs need not survive it.
    count=None
    for index in range(4):
        with switch() as content:
            sd=Storage(content)
            folder=sd.child(sd.child(sd.sd_card(),"switch"),NEW_DIR)
            objects=sd.matching_files(folder)
            if not 1<=len(objects)<=4 or (count is not None and len(objects)!=count):
                raise IOError("MTP 目标枚举不稳定，未确认传输结果；不覆盖或删除文件")
            count=len(objects)
            if sd.digest(objects[index],len(data))!=(len(data),digest):
                raise IOError("目标回读与本地包不符；不会覆盖或删除文件")
        if index+1==count:break
    print(f"已从 Switch SD 卡回读 {len(data)} 字节；SHA-256 {digest}",flush=True)


if __name__=="__main__":
    main()
