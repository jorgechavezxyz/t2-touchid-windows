// SPDX-License-Identifier: GPL-2.0-only
// T2TouchIdTool: user-mode Touch ID tool for Apple T2 Macs on Windows (OpenBootCamp, separate GPL component).
// Protocol facts from macintog/t2touch (GPL-2.0-only) and macintog/t2-platform-research (MIT); re-implemented, not copied.
// Step 4e-2 ("inventory"): BiometricKit pre-client order (0x01, 0x31 master, 0x31 user, setClientVersion),
// read-only inventory twice, then T2SepTransport ACTIVATE, inventory twice again, RELEASE.
// "enroll" (step 4e-3) adds the first fingerprint; "save" (step 4e-4) exports and confirms the Catacombs + BioLockout.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using Microsoft.Win32.SafeHandles;

static class BPlist {
    // ---- writer (supports long, bool, string(ascii), byte[], List<object>) ----
    public static byte[] Write(object root) {
        var objs = new List<byte[]>();
        Encode(root, objs);
        var ms = new MemoryStream();
        var offsets = new List<long>();
        ms.Write(Encoding.ASCII.GetBytes("bplist00"), 0, 8);
        foreach (var o in objs) { offsets.Add(ms.Position); ms.Write(o, 0, o.Length); }
        long tableOff = ms.Position;
        foreach (var off in offsets) WriteBE(ms, off, 8);
        var trailer = new byte[32];
        trailer[6] = 8; trailer[7] = 2;
        PutBE(trailer, 8, objs.Count, 8); PutBE(trailer, 16, 0, 8); PutBE(trailer, 24, tableOff, 8);
        ms.Write(trailer, 0, 32);
        return ms.ToArray();
    }
    static int Encode(object v, List<byte[]> objs) {
        int idx = objs.Count; objs.Add(null);
        var ms = new MemoryStream();
        if (v is bool) ms.WriteByte((bool)v ? (byte)0x09 : (byte)0x08);
        else if (v is int || v is long) { long n = Convert.ToInt64(v); ms.WriteByte(0x13); WriteBE(ms, n, 8); }
        else if (v is string) { var b = Encoding.ASCII.GetBytes((string)v); Hdr(ms, 0x5, b.Length); ms.Write(b, 0, b.Length); }
        else if (v is byte[]) { var b = (byte[])v; Hdr(ms, 0x4, b.Length); ms.Write(b, 0, b.Length); }
        else if (v is List<object>) {
            var l = (List<object>)v; var refs = new List<int>();
            foreach (var e in l) refs.Add(Encode(e, objs));
            Hdr(ms, 0xA, l.Count); foreach (var r in refs) WriteBE(ms, r, 2);
        } else throw new ArgumentException("unsupported " + v);
        objs[idx] = ms.ToArray(); return idx;
    }
    static void Hdr(Stream s, int type, int len) {
        if (len < 15) s.WriteByte((byte)((type << 4) | len));
        else { s.WriteByte((byte)((type << 4) | 0xF)); s.WriteByte(0x13); WriteBE(s, len, 8); }
    }
    static void WriteBE(Stream s, long v, int n) { for (int i = n - 1; i >= 0; i--) s.WriteByte((byte)(v >> (8 * i))); }
    static void PutBE(byte[] b, int at, long v, int n) { for (int i = 0; i < n; i++) b[at + i] = (byte)(v >> (8 * (n - 1 - i))); }
    // ---- reader ----
    public static object Read(byte[] d) {
        if (d.Length < 40 || Encoding.ASCII.GetString(d, 0, 6) != "bplist") throw new InvalidDataException("not bplist");
        int t = d.Length - 32; int offSize = d[t + 6], refSize = d[t + 7];
        long num = BE(d, t + 8, 8), top = BE(d, t + 16, 8), tab = BE(d, t + 24, 8);
        var offs = new long[num];
        for (long i = 0; i < num; i++) offs[i] = BE(d, (int)(tab + i * offSize), offSize);
        return Obj(d, offs, refSize, (int)top, 0);
    }
    static long BE(byte[] d, int at, int n) { long v = 0; for (int i = 0; i < n; i++) v = (v << 8) | d[at + i]; return v; }
    static object Obj(byte[] d, long[] offs, int rs, int i, int depth) {
        if (depth > 32) throw new InvalidDataException("too deep");
        int p = (int)offs[i]; int m = d[p]; int hi = m >> 4, lo = m & 0xF;
        Func<int> len = () => { if (lo != 0xF) { p += 1; return lo; } int ib = 1 << (d[p + 1] & 0xF); int L = (int)BE(d, p + 2, ib); p += 2 + ib; return L; };
        switch (hi) {
            case 0x0: return lo == 0x9 ? (object)true : lo == 0x8 ? (object)false : null;
            case 0x1: { int n = 1 << lo; long v = BE(d, p + 1, n); if (n == 4) v = (int)v; return v; }
            case 0x2: return lo == 3 ? BitConverter.Int64BitsToDouble(BE(d, p + 1, 8)) : (object)"<real>";
            case 0x3: return "<date>";
            case 0x4: { int L = len(); var b = new byte[L]; Array.Copy(d, p, b, 0, L); return b; }
            case 0x5: { int L = len(); return Encoding.ASCII.GetString(d, p, L); }
            case 0x6: { int L = len(); return Encoding.BigEndianUnicode.GetString(d, p, L * 2); }
            case 0x8: return "<uid " + BE(d, p + 1, lo + 1) + ">";
            case 0xA: { int L = len(); var l = new List<object>(); for (int k = 0; k < L; k++) l.Add(Obj(d, offs, rs, (int)BE(d, p + k * rs, rs), depth + 1)); return l; }
            case 0xD: { int L = len(); var dict = new SortedDictionary<string, object>();
                for (int k = 0; k < L; k++) dict[Convert.ToString(Obj(d, offs, rs, (int)BE(d, p + k * rs, rs), depth + 1))] = Obj(d, offs, rs, (int)BE(d, p + (L + k) * rs, rs), depth + 1);
                return dict; }
        }
        return "<marker 0x" + m.ToString("x2") + ">";
    }
}

class Bridge {
    const ushort MAGIC = 0xB892; const int HELO = 1, MSG = 2;
    NetworkStream s;
    public Bridge(NetworkStream s) { this.s = s; }
    byte[] Exact(int n) { var b = new byte[n]; int got = 0; while (got < n) { int r = s.Read(b, got, n - got); if (r <= 0) throw new EndOfStreamException("peer closed"); got += r; } return b; }
    public int ReadFrame(out byte[] body) {
        var h = Exact(16);
        if (BitConverter.ToUInt16(h, 0) != MAGIC) throw new InvalidDataException("bad magic");
        int type = (int)BitConverter.ToUInt32(h, 4); long len = BitConverter.ToInt64(h, 8);
        if (len < 0 || len > (16 << 20)) throw new InvalidDataException("bad length");
        body = Exact((int)len); return type;
    }
    void Send(int type, byte[] body) {
        var h = new byte[16];
        BitConverter.GetBytes(MAGIC).CopyTo(h, 0); BitConverter.GetBytes((ushort)1).CopyTo(h, 2);
        BitConverter.GetBytes((uint)type).CopyTo(h, 4); BitConverter.GetBytes((long)body.Length).CopyTo(h, 8);
        s.Write(h, 0, 16); s.Write(body, 0, body.Length);
    }
    public void SendHelo(long ver) {
        string j = "{\"MaxSupportedProtocolVersion\":1,\"OSBuild\":\"Windows\",\"BridgeXPCVersion\":" + ver + ",\"ProcessName\":\"t2-touchid-tool\"}";
        Send(HELO, Encoding.UTF8.GetBytes(j));
    }
    public object WaitEvent(Socket sock, int ms) {
        if (!sock.Poll(ms * 1000, SelectMode.SelectRead)) return null;
        byte[] body; int t = ReadFrame(out body);
        if (t != MSG) throw new InvalidDataException("expected message frame, got " + t);
        var env = BPlist.Read(body) as List<object>;
        if (env == null || env.Count != 4 || !(env[1] is bool) || (bool)env[1]) throw new InvalidDataException("unexpected asynchronous envelope");
        Send(MSG, BPlist.Write(new List<object> { 1L, true, env[2], new List<object> { 0L } }));
        return env[3];
    }
    public object Request(List<object> payload, List<object> events) {
        string id = Guid.NewGuid().ToString().ToUpperInvariant();
        Send(MSG, BPlist.Write(new List<object> { 1L, false, id, payload }));
        while (true) {
            byte[] body; int t = ReadFrame(out body);
            if (t != MSG) throw new InvalidDataException("expected message frame, got " + t);
            var env = BPlist.Read(body) as List<object>;
            if (env == null || env.Count != 4) throw new InvalidDataException("bad envelope");
            if (env[1] is bool && (bool)env[1]) {
                if ((string)env[2] != id) throw new InvalidDataException("reply id mismatch");
                return env[3];
            }
            events.Add(env[3]);
            if (events.Count > 64) throw new InvalidDataException("event flood");
            Send(MSG, BPlist.Write(new List<object> { 1L, true, env[2], new List<object> { 0L } }));
        }
    }
    // No-reply Bridge notification (Apple's envelope with the nil-sentinel id), e.g. [12, true/false] = hold/release
    // the bridgeOS activity transaction around a biometric operation.
    public void Notify(List<object> payload) { Send(MSG, BPlist.Write(new List<object> { 1L, false, "d4161201-daf5-4bbd-ae4f-9bf319fabbe0", payload })); }
    public object Bio(int cmd, byte[] data, int cap, List<object> events) { return Bio(cmd, data, cap, events, 1, 0); }
    public object Bio(int cmd, byte[] data, int cap, List<object> events, int ver, int value) {
        var inner = new byte[8 + data.Length];
        BitConverter.GetBytes((ushort)0x4D42).CopyTo(inner, 0); BitConverter.GetBytes((ushort)cmd).CopyTo(inner, 2);
        BitConverter.GetBytes((ushort)ver).CopyTo(inner, 4); BitConverter.GetBytes((ushort)value).CopyTo(inner, 6);
        data.CopyTo(inner, 8);
        return Request(new List<object> { 3L, 0L, inner, (long)cap }, events);
    }
}

// Minimal RemoteXPC (HTTP/2 + XPC) client: only the RSD peer-info handshake.
static class Rsd {
    static void Frame(Stream s, int type, int flags, int stream, byte[] p) {
        var h = new byte[9]; h[0] = (byte)(p.Length >> 16); h[1] = (byte)(p.Length >> 8); h[2] = (byte)p.Length;
        h[3] = (byte)type; h[4] = (byte)flags; h[5] = (byte)(stream >> 24); h[6] = (byte)(stream >> 16); h[7] = (byte)(stream >> 8); h[8] = (byte)stream;
        s.Write(h, 0, 9); s.Write(p, 0, p.Length);
    }
    static byte[] Exact(Stream s, int n) { var b = new byte[n]; int g = 0; while (g < n) { int r = s.Read(b, g, n - g); if (r <= 0) throw new EndOfStreamException(); g += r; } return b; }
    class W { public MemoryStream m = new MemoryStream();
        public W U32(uint v) { m.Write(BitConverter.GetBytes(v), 0, 4); return this; }
        public W U64(ulong v) { m.Write(BitConverter.GetBytes(v), 0, 8); return this; }
        public W Raw(byte[] b) { m.Write(b, 0, b.Length); return this; }
        public W Pad() { while (m.Length % 4 != 0) m.WriteByte(0); return this; } }
    static byte[] CStr(string s) { var b = Encoding.UTF8.GetBytes(s); var r = new byte[b.Length + 1]; b.CopyTo(r, 0); return r; }
    // values: string, ulong, bool, Guid, Dictionary<string,object>
    static void Obj(W w, object v) {
        if (v is string) { var b = CStr((string)v); w.U32(0x9000).U32((uint)b.Length).Raw(b).Pad(); }
        else if (v is ulong) w.U32(0x4000).U64((ulong)v);
        else if (v is bool) w.U32(0x2000).U32((bool)v ? 1u : 0u);
        else if (v is Guid) w.U32(0xA000).Raw(((Guid)v).ToByteArray());
        else if (v is Dictionary<string, object>) {
            var inner = new W(); var d = (Dictionary<string, object>)v; inner.U32((uint)d.Count);
            foreach (var kv in d) { inner.Raw(CStr(kv.Key)).Pad(); Obj(inner, kv.Value); }
            var ib = inner.m.ToArray(); w.U32(0xF000).U32((uint)ib.Length).Raw(ib);
        } else throw new ArgumentException();
    }
    static byte[] Wrapper(uint flags, ulong msgId, object payload) {
        byte[] pl = new byte[0];
        if (payload != null) { var w = new W(); w.U32(0x42133742).U32(5); Obj(w, payload); pl = w.m.ToArray(); }
        return new W().U32(0x29B00B92).U32(flags).U64((ulong)pl.Length).U64(msgId).Raw(pl).m.ToArray();
    }
    // decoder -> object graph (dict = SortedDictionary)
    static object Dec(byte[] b, ref int p) {
        uint t = BitConverter.ToUInt32(b, p); p += 4;
        switch (t) {
            case 0x1000: return null;
            case 0x2000: { bool v = BitConverter.ToUInt32(b, p) != 0; p += 4; return v; }
            case 0x3000: { long v = BitConverter.ToInt64(b, p); p += 8; return v; }
            case 0x4000: { ulong v = BitConverter.ToUInt64(b, p); p += 8; return v; }
            case 0x5000: { double v = BitConverter.ToDouble(b, p); p += 8; return v; }
            case 0x7000: { p += 8; return "<date>"; }
            case 0x8000: { int L = (int)BitConverter.ToUInt32(b, p); p += 4; var d = new byte[L]; Array.Copy(b, p, d, 0, L); p += (L + 3) & ~3; return d; }
            case 0x9000: { int L = (int)BitConverter.ToUInt32(b, p); p += 4; var s = Encoding.UTF8.GetString(b, p, Math.Max(0, L - 1)); p += (L + 3) & ~3; return s; }
            case 0xA000: { var g = new byte[16]; Array.Copy(b, p, g, 0, 16); p += 16; return new Guid(g); }
            case 0xE000: { p += 4; int n = (int)BitConverter.ToUInt32(b, p); p += 4; var l = new List<object>(); for (int i = 0; i < n; i++) l.Add(Dec(b, ref p)); return l; }
            case 0xF000: { p += 4; int n = (int)BitConverter.ToUInt32(b, p); p += 4; var d = new SortedDictionary<string, object>();
                for (int i = 0; i < n; i++) { int e = Array.IndexOf(b, (byte)0, p); string k = Encoding.UTF8.GetString(b, p, e - p); p = (e + 1 + 3) & ~3; d[k] = Dec(b, ref p); } return d; }
        }
        throw new InvalidDataException("xpc type 0x" + t.ToString("x"));
    }
    public static SortedDictionary<string, object> PeerInfo(IPAddress host, int port) {
        using (var c = new TcpClient(AddressFamily.InterNetworkV6)) {
            c.NoDelay = true; if (!c.ConnectAsync(host, port).Wait(2000)) throw new TimeoutException("connect");
            var s = c.GetStream(); s.ReadTimeout = 4000;
            var pre = Encoding.ASCII.GetBytes("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"); s.Write(pre, 0, pre.Length);
            var st = new byte[12]; st[1] = 3; st[5] = 100; st[7] = 4; st[8] = 0x01; // MAX_CONCURRENT_STREAMS=100, INITIAL_WINDOW=16MiB
            Frame(s, 4, 0, 0, st);
            uint inc = 16 * 1024 * 1024 - 65535; Frame(s, 8, 0, 0, new byte[] { (byte)(inc >> 24), (byte)(inc >> 16), (byte)(inc >> 8), (byte)inc });
            Frame(s, 1, 4, 1, new byte[0]);
            Frame(s, 0, 0, 1, Wrapper(1, 0, new Dictionary<string, object>()));
            Frame(s, 1, 4, 3, new byte[0]);
            Frame(s, 0, 0, 1, Wrapper(0x0201, 0, null));
            Frame(s, 0, 0, 3, Wrapper(0x00400001, 0, null));
            var handshake = new Dictionary<string, object> {
                { "MessageType", "Handshake" }, { "MessagingProtocolVersion", 7UL }, { "UUID", Guid.NewGuid() },
                { "Properties", new Dictionary<string, object> { { "RemoteXPCVersionFlags", 0x0100000000000006UL }, { "SensitivePropertiesVisible", true } } },
                { "Services", new Dictionary<string, object>() } };
            bool sentHs = false; var buf = new Dictionary<int, MemoryStream>();
            for (int frames = 0; frames < 200; frames++) {
                var h = Exact(s, 9); int len = (h[0] << 16) | (h[1] << 8) | h[2]; int type = h[3], flags = h[4];
                int sid = ((h[5] & 0x7F) << 24) | (h[6] << 16) | (h[7] << 8) | h[8];
                var p = Exact(s, len);
                if (type == 4 && (flags & 1) == 0) { Frame(s, 4, 1, 0, new byte[0]); if (!sentHs) { Frame(s, 0, 0, 1, Wrapper(0x101, 0, handshake)); sentHs = true; } continue; }
                if (type == 7) throw new IOException("GOAWAY");
                if (type != 0) continue;
                if (!buf.ContainsKey(sid)) buf[sid] = new MemoryStream();
                buf[sid].Write(p, 0, p.Length);
                var all = buf[sid].ToArray();
                if (all.Length < 24) continue;
                long size = BitConverter.ToInt64(all, 8);
                if (all.Length < 24 + size) continue;
                buf[sid] = new MemoryStream(); buf[sid].Write(all, (int)(24 + size), all.Length - (int)(24 + size));
                if (size < 8) continue;
                int q = 32; var o = Dec(all, ref q) as SortedDictionary<string, object>;
                if (o != null && o.ContainsKey("Services")) return o;
            }
            throw new IOException("no peer info");
        }
    }
}

// ---------------- SEP transport driver (T2SepTransport) ----------------
static class Sep {
    const uint IOCTL_ACTIVATE = 0x0022E014, IOCTL_RELEASE = 0x0022E018;
    const uint ACTIVATE_ACK = 0x56544341;
    const int KEYBAG_MAX = 16000, REQ_SIZE = 4 + 4 + 16 + 16 + 4 + KEYBAG_MAX, RES_SIZE = 1148, REL_SIZE = 24;
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern SafeFileHandle CreateFileW(string name, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr tmpl);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(SafeFileHandle h, uint code, byte[] inBuf, int inLen, byte[] outBuf, int outLen, out int ret, IntPtr ov);

    static SafeFileHandle Open() {
        var h = CreateFileW(@"\\.\T2SepTransport", 0xC0000000, 0, IntPtr.Zero, 3, 0, IntPtr.Zero);
        if (h.IsInvalid) throw new IOException("open T2SepTransport failed: " + Marshal.GetLastWin32Error());
        return h;
    }
    static uint U32(byte[] b, int o) { return BitConverter.ToUInt32(b, o); }
    static int S8(byte[] b, int o) { return (sbyte)b[o]; }

    public class ActResult { public uint Code, Step, AlreadyReady, Live, Sls0, Sls1; public byte[] Target = new byte[16]; public string Line; }

    // Secret and keybag are wiped from managed memory after the call.
    public static ActResult Activate(byte[] keybag, byte[] secret, byte[] bagUuid, uint uid) {
        var rq = new byte[REQ_SIZE]; var rs = new byte[RES_SIZE]; int got;
        try {
            BitConverter.GetBytes(ACTIVATE_ACK).CopyTo(rq, 0); BitConverter.GetBytes(uid).CopyTo(rq, 4);
            bagUuid.CopyTo(rq, 8); secret.CopyTo(rq, 24);
            BitConverter.GetBytes((uint)keybag.Length).CopyTo(rq, 40); keybag.CopyTo(rq, 44);
            using (var h = Open())
                if (!DeviceIoControl(h, IOCTL_ACTIVATE, rq, rq.Length, rs, rs.Length, out got, IntPtr.Zero)) throw new IOException("ACTIVATE ioctl failed: " + Marshal.GetLastWin32Error());
        } finally { Array.Clear(rq, 0, rq.Length); }
        var r = new ActResult { Code = U32(rs, 4), Step = U32(rs, 8), AlreadyReady = U32(rs, 12), Live = U32(rs, 16), Sls0 = U32(rs, 52), Sls1 = U32(rs, 56) };
        Array.Copy(rs, 1132, r.Target, 0, 16); Array.Clear(rs, 1132, 16);
        r.Line = string.Format("ACTIVATE code=0x{0:x8} step={1} alreadyReady={2} live={3} load{{sep={4} handle={5}}} uuidMatches={6} bind={7} sls0=0x{8:x} " +
            "config{{sep={9} len={10}}} acm=0x{11:x8} preflight{{result={12} type={13}}} verify{{sep={14} first={15}}} policy={16} transition{{sep={17} first={18}}} sls1=0x{19:x} " +
            "aliasMatch={20}/{21} cleanup{{tgt={22} in={23} unload={24}}}",
            r.Code, r.Step, r.AlreadyReady, r.Live, S8(rs, 24), BitConverter.ToInt32(rs, 20), U32(rs, 32), S8(rs, 25), r.Sls0,
            S8(rs, 26), U32(rs, 1092), U32(rs, 1096), U32(rs, 1100), U32(rs, 1104), S8(rs, 27), U32(rs, 1116), U32(rs, 1108), S8(rs, 28), U32(rs, 1124), r.Sls1,
            U32(rs, 40), U32(rs, 44), S8(rs, 1128), S8(rs, 1129), S8(rs, 1130));
        return r;
    }

    public static string Release() {
        var rs = new byte[REL_SIZE]; int got;
        using (var h = Open())
            if (!DeviceIoControl(h, IOCTL_RELEASE, null, 0, rs, rs.Length, out got, IntPtr.Zero)) return "RELEASE ioctl failed: " + Marshal.GetLastWin32Error();
        return string.Format("RELEASE code=0x{0:x8} targetDel=0x{1:x8} inputDel=0x{2:x8} unload{{transport=0x{3:x8} sep={4}}}", U32(rs, 4), U32(rs, 8), U32(rs, 12), U32(rs, 16), S8(rs, 20));
    }
}

// ---------------- host state (C:\ProgramData\OpenBootCamp\TouchID) ----------------
static class State {
    public const string Dir = @"C:\ProgramData\OpenBootCamp\TouchID";
    public static byte[] Unprotect(string name) {
        var raw = File.ReadAllBytes(Path.Combine(Dir, name));
        return ProtectedData.Unprotect(raw, null, DataProtectionScope.LocalMachine);
    }
    public static string JournalPath { get { return Path.Combine(Dir, "provision-journal.txt"); } }
    public static byte[] BagUuid() {
        var m = Regex.Match(File.ReadAllText(JournalPath), "BAG-UUID ([0-9a-fA-F-]{36})");
        if (!m.Success) throw new InvalidDataException("no BAG-UUID in the journal");
        var hex = m.Groups[1].Value.Replace("-", ""); var u = new byte[16];
        for (int i = 0; i < 16; i++) u[i] = Convert.ToByte(hex.Substring(2 * i, 2), 16);
        return u;
    }
    public static void Journal(string line) {
        string l = DateTime.UtcNow.ToString("yyyy-MM-ddTHH:mm:ssZ") + " " + line + "\r\n";
        using (var f = new FileStream(JournalPath, FileMode.Append, FileAccess.Write, FileShare.Read, 4096, FileOptions.WriteThrough)) {
            var b = Encoding.ASCII.GetBytes(l); f.Write(b, 0, b.Length); f.Flush(true);
        }
        Console.Write(l);
    }
}

// ---------------- BiometricKit session ----------------
class Bio {
    public const string NilSentinel = "d4161201-daf5-4bbd-ae4f-9bf319fabbe0";
    readonly Bridge br; readonly uint uid; public List<object> Events = new List<object>();
    public Bio(Bridge br, uint uid) { this.br = br; this.uid = uid; }

    // reply [status, output]: returns status, output (nil sentinel / missing -> empty)
    public static long Status(object reply, out byte[] output) {
        output = new byte[0];
        var l = reply as List<object>;
        if (l == null || l.Count < 1 || l.Count > 2) throw new InvalidDataException("biometric reply malformed: " + Program.Show(reply));
        long st = Convert.ToInt64(l[0]);
        if (l.Count == 2) {
            if (l[1] is byte[]) output = (byte[])l[1];
            else if (!(l[1] is string && (string)l[1] == NilSentinel) && l[1] != null) throw new InvalidDataException("unexpected output: " + Program.Show(l[1]));
        }
        return st;
    }
    public long Cmd(int cmd, byte[] data, int cap, out byte[] output) { return Status(br.Bio(cmd, data, cap, Events), out output); }
    public long Cmd(int cmd, byte[] data, int cap, out byte[] output, int ver, int value) { return Status(br.Bio(cmd, data, cap, Events, ver, value), out output); }
    // Status must be 0; returns the output.
    public byte[] Must(int cmd, byte[] data, int cap, string what) {
        byte[] o; long st = Cmd(cmd, data, cap, out o);
        if (st != 0) throw new InvalidOperationException(what + " (0x" + cmd.ToString("x2") + ") status 0x" + ((uint)st).ToString("x"));
        return o;
    }
    public byte[] UidBytes() { return BitConverter.GetBytes(uid); }
    byte[] Uid() { return BitConverter.GetBytes(uid); }

    // One inventory snapshot. Identity records and Catacomb identifiers are summarized, not printed.
    public string Snapshot() {
        var sb = new StringBuilder(); byte[] o;
        long s = Cmd(0x01, new byte[0], 4, out o); sb.AppendFormat("proto={0}:{1} ", Hx(s), o.Length == 4 ? BitConverter.ToUInt32(o, 0).ToString() : "len" + o.Length);
        s = Cmd(0x51, new byte[0], 400, out o); sb.AppendFormat("global={0}:{1}rec ", Hx(s), o.Length / 40.0);
        s = Cmd(0x0F, new byte[0], 4, out o); sb.AppendFormat("max={0}:{1} ", Hx(s), o.Length == 4 ? BitConverter.ToUInt32(o, 0).ToString() : "len" + o.Length);
        s = Cmd(0x42, Uid(), 200, out o); sb.AppendFormat("user={0}:{1}rec ", Hx(s), o.Length / 20.0);
        s = Cmd(0x41, Uid(), 4, out o); sb.AppendFormat("free={0}:{1} ", Hx(s), o.Length == 4 ? BitConverter.ToUInt32(o, 0).ToString() : "len" + o.Length);
        s = Cmd(0x38, Uid(), 16, out o); sb.AppendFormat("ccUuid={0}:len{1} ", Hx(s), o.Length);
        s = Cmd(0x3A, Uid(), 33, out o); sb.AppendFormat("ccHash={0}:len{1} ", Hx(s), o.Length);
        s = Cmd(0x3C, new byte[0], 4096, out o); sb.AppendFormat("ccState={0}:len{1}:{2} ", Hx(s), o.Length, BitConverter.ToString(o.Take(48).ToArray()).Replace("-", "").ToLowerInvariant());
        s = Cmd(0x27, Uid(), 4, out o); sb.AppendFormat("sks={0}:{1}", Hx(s), o.Length == 4 ? "0x" + BitConverter.ToUInt32(o, 0).ToString("x") : "len" + o.Length);
        return sb.ToString();
    }
    static string Hx(long v) { return v == 0 ? "0" : "0x" + ((uint)v).ToString("x"); }
}

static class Program {
    public static string Show(object o) {
        if (o == null) return "null";
        if (o is byte[]) return "<" + ((byte[])o).Length + " bytes>";
        if (o is List<object>) return "[" + string.Join(", ", ((List<object>)o).Select(Show)) + "]";
        if (o is SortedDictionary<string, object>) return "{" + string.Join(", ", ((SortedDictionary<string, object>)o).Select(kv => kv.Key + ": " + Show(kv.Value))) + "}";
        if (o is string) return (string)o == Bio.NilSentinel ? "nil" : "\"" + Regex.Replace((string)o, "[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}", "<uuid>") + "\"";
        return Convert.ToString(o);
    }

    static int NcmScope() {
        foreach (var ni in NetworkInterface.GetAllNetworkInterfaces())
            if (ni.Description.IndexOf("NCM", StringComparison.OrdinalIgnoreCase) >= 0 && ni.OperationalStatus == OperationalStatus.Up)
                return ni.GetIPProperties().GetIPv6Properties().Index;
        throw new IOException("T2 NCM interface not found or not up");
    }

    // RSD discovery -> BiometricKit port -> BridgeXPC session with HELO and getBridgeVersion only.
    static Bridge Connect(TcpClient c, out long clientVersion) {
        var peer = IPAddress.Parse("fe80::aede:48ff:fe33:4455"); peer.ScopeId = NcmScope();
        var info = Rsd.PeerInfo(peer, 59602);
        var svc = (info["Services"] as SortedDictionary<string, object>)["com.apple.eos.BiometricKit"] as SortedDictionary<string, object>;
        int port = int.Parse(Convert.ToString(svc["Port"]));
        if (!c.ConnectAsync(peer, port).Wait(2000)) throw new TimeoutException("BiometricKit connect");
        c.NoDelay = true;
        var s = c.GetStream(); s.ReadTimeout = 8000; s.WriteTimeout = 3000;
        var br = new Bridge(s); byte[] helo;
        if (br.ReadFrame(out helo) != 1) throw new InvalidDataException("no HELO");
        var m = Regex.Match(Encoding.UTF8.GetString(helo), "\"BridgeXPCVersion\"\\s*:\\s*(\\d+)");
        if (!m.Success) throw new InvalidDataException("HELO without BridgeXPCVersion");
        br.SendHelo(long.Parse(m.Groups[1].Value));
        var gv = br.Request(new List<object> { 0L }, new List<object>()) as List<object>;
        if (gv == null || gv.Count != 2 || Convert.ToInt64(gv[0]) != 0) throw new InvalidDataException("getBridgeVersion failed");
        clientVersion = Math.Min(Convert.ToInt64(gv[1]), 2);
        Console.WriteLine("BiometricKit port " + port + ", bridge version " + gv[1] + ", BridgeXPC " + m.Groups[1].Value);
        return br;
    }

    // Step 4e-2: corrected pre-client order + double inventory, before and after activation.
    static int Inventory() {
        const uint uid = 501;
        int rc = 1; bool live = false;
        using (var c = new TcpClient(AddressFamily.InterNetworkV6)) {
            long cv; var br = Connect(c, out cv); var bio = new Bio(br, uid); byte[] o;
            State.Journal("INVENTORY-INTENT uid=501 (pre-client 0x01, 0x31 master, 0x31 user, setClientVersion; double inventory; activate; double inventory; release)");
            long ps = 0; byte[] po = new byte[0];
            for (int i = 0; i < 3 && po.Length != 4; i++) ps = bio.Cmd(0x01, new byte[0], 4, out po);
            State.Journal(string.Format("PRECLIENT 0x01 status=0x{0:x} out={1}", (uint)ps, po.Length == 4 ? BitConverter.ToUInt32(po, 0).ToString() : "len" + po.Length));
            if (po.Length != 4) { State.Journal("STOP: protocol preflight gave no 4-byte answer; nothing else sent"); return 1; }
            foreach (uint comp in new[] { 0xFFFFFFFFu, uid }) {
                long st = bio.Cmd(0x31, BitConverter.GetBytes(comp), 0, out o);
                State.Journal(string.Format("PRECLIENT 0x31 component=0x{0:x8} status=0x{1:x} outLen={2} events={3}", comp, (uint)st, o.Length, bio.Events.Count));
                if (st != 0) { State.Journal("STOP: empty-component preparation refused"); return 1; }
            }
            var set = br.Request(new List<object> { 10L, cv }, bio.Events) as List<object>;
            State.Journal("setClientVersion(" + cv + ") -> " + Show(set));
            if (set == null || set.Count != 1 || Convert.ToInt64(set[0]) != 0) return 1;

            string a1 = bio.Snapshot(), a2 = bio.Snapshot();
            State.Journal("INVENTORY-BEFORE " + a1);
            State.Journal("INVENTORY-BEFORE-STABLE " + (a1 == a2 ? "yes" : "NO second=" + a2));

            byte[] kb = State.Unprotect("user.kb.dpapi"), secret = State.Unprotect("activation-secret.dpapi");
            Sep.ActResult ar;
            try { ar = Sep.Activate(kb, secret, State.BagUuid(), uid); }
            finally { Array.Clear(kb, 0, kb.Length); Array.Clear(secret, 0, secret.Length); }
            State.Journal(ar.Line);
            live = ar.Live == 1;
            try {
                if (ar.Code == 0) {
                    string b1 = bio.Snapshot(), b2 = bio.Snapshot();
                    State.Journal("INVENTORY-AFTER " + b1);
                    State.Journal("INVENTORY-AFTER-STABLE " + (b1 == b2 ? "yes" : "NO second=" + b2));
                    rc = (a1 == a2 && b1 == b2) ? 0 : 1;
                }
            } finally {
                if (live) State.Journal(Sep.Release());
            }
            State.Journal("SERVICE-EVENTS count=" + bio.Events.Count + (bio.Events.Count > 0 ? " first=" + Show(bio.Events[0]) : ""));
        }
        return rc;
    }

    // ---------------- step 4e-3: first enrollment ----------------
    const uint SVC_BRIDGE = 0xE3FF8000, SVC_STATUS = 0xE3FF8001, SVC_RESULT = 0xE3FF8003, SVC_STATS = 0xE3FF8004,
               SVC_RECOVERY = 0xE3FF8009, SVC_SKS = 0xE3FF800A;
    static readonly int[][] NoopRanges = { new[] {0,50}, new[] {52,57}, new[] {59,59}, new[] {69,69}, new[] {71,73}, new[] {75,77},
        new[] {79,79}, new[] {81,84}, new[] {89,92}, new[] {94,97}, new[] {356,500} };

    static bool Preclient(Bio bio, Bridge br, long cv, uint uid) {
        byte[] po = new byte[0], o; long ps = 0;
        for (int i = 0; i < 3 && po.Length != 4; i++) ps = bio.Cmd(0x01, new byte[0], 4, out po);
        State.Journal(string.Format("PRECLIENT 0x01 status=0x{0:x} outLen={1}", (uint)ps, po.Length));
        if (po.Length != 4) return false;
        foreach (uint comp in new[] { 0xFFFFFFFFu, uid }) {
            long st = bio.Cmd(0x31, BitConverter.GetBytes(comp), 0, out o);
            State.Journal(string.Format("PRECLIENT 0x31 component=0x{0:x8} status=0x{1:x}", comp, (uint)st));
            if (st != 0) return false;
        }
        var set = br.Request(new List<object> { 10L, cv }, bio.Events) as List<object>;
        State.Journal("setClientVersion(" + cv + ") -> " + Show(set));
        return set != null && set.Count == 1 && Convert.ToInt64(set[0]) == 0;
    }

    // 0x28 daemon info: u32 components, u32 identity capacity, byte 22 = calibration loaded
    static uint[] DaemonInfo(Bio bio) {
        var o = bio.Must(0x28, new byte[0], 23, "daemon info");
        if (o.Length != 23 || o[22] > 1) throw new InvalidDataException("daemon info malformed (len " + o.Length + ")");
        return new[] { BitConverter.ToUInt32(o, 0), BitConverter.ToUInt32(o, 4), (uint)o[22] };
    }

    // 0x3C records are (u32 component, u32 state); the user must be securely loaded (state & 3 == 3).
    static string UserLoaded(Bio bio, uint comps, uint uid) {
        var o = bio.Must(0x3C, new byte[0], (int)(comps + 1) * 8, "Catacomb state");
        if (o.Length % 8 != 0) throw new InvalidDataException("Catacomb state malformed");
        int hits = 0;
        for (int i = 0; i < o.Length; i += 8) if (BitConverter.ToUInt32(o, i) == uid && (BitConverter.ToUInt32(o, i + 4) & 3) == 3) hits++;
        if (hits != 1) throw new InvalidOperationException("user " + uid + " is not securely loaded in the Catacomb state");
        return BitConverter.ToString(o).Replace("-", "").ToLowerInvariant();
    }

    // t2touch Mesa preparation, in order. Everything here is preparation; nothing is enrolled.
    static void PrepareSensor(Bio bio, Bridge br, uint uid) {
        var r = bio.Must(0x53, new byte[0], 1, "sensor readiness");
        if (r.Length != 1 || r[0] != 1) throw new InvalidOperationException("sensor not ready");
        long st = -1; byte[] o;
        for (int i = 0; i < 3 && st != 0; i++) st = bio.Cmd(0x02, new byte[0], 0, out o, 1, 2);
        if (st != 0) throw new InvalidOperationException("sensor reset failed: 0x" + ((uint)st).ToString("x"));
        if (bio.Must(0x35, new byte[0], 12, "sensor info").Length != 12) throw new InvalidDataException("sensor info length");
        var di = DaemonInfo(bio);
        State.Journal(string.Format("MESA ready=1 reset=0 daemon{{components={0} capacity={1} calibrated={2}}}", di[0], di[1], di[2]));
        if (di[2] == 0) {
            byte[] blob = null; int source = 0;
            foreach (var m in new[] { new[] { 11, 3 }, new[] { 5, 2 } }) {
                var rep = br.Request(new List<object> { (long)m[0] }, bio.Events) as List<object>;
                if (rep != null && rep.Count == 1 && rep[0] is byte[] && ((byte[])rep[0]).Length > 0) { blob = (byte[])rep[0]; source = m[1]; break; }
            }
            if (blob == null) throw new InvalidOperationException("no sensor calibration available");
            st = bio.Cmd(0x20, blob, 0, out o, 1, source);
            State.Journal(string.Format("MESA calibration source={0} len={1} status=0x{2:x}", source, blob.Length, (uint)st));
            if (st != 0) throw new InvalidOperationException("calibration load failed");
            var d2 = DaemonInfo(bio);
            if (d2[0] != di[0] || d2[1] != di[1] || d2[2] != 1) throw new InvalidOperationException("calibration not loaded");
        }
        bio.Must(0x0C, new byte[0], 0, "residual-operation cancel");
        bio.Must(0x31, bio.UidBytes(), 0, "no-Catacomb user selection");               // first enrollment only (D206)
        var a = DaemonInfo(bio); string s1 = UserLoaded(bio, a[0], uid);
        var ids = bio.Must(0x42, bio.UidBytes(), (int)a[1] * 20, "identity list");
        if (ids.Length != 0) throw new InvalidOperationException("user already has " + ids.Length / 20 + " identity record(s): first-enrollment path refused");
        var b = DaemonInfo(bio); string s2 = UserLoaded(bio, b[0], uid);
        if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2] || s1 != s2) throw new InvalidOperationException("sensor/Catacomb state changed during preparation");
        var sys = bio.Must(0x43, new byte[0], 28, "system protected configuration");
        var usr = bio.Must(0x2E, bio.UidBytes(), 32, "user protected configuration");
        if (sys.Length != 28 || usr.Length != 32) throw new InvalidDataException("protected configuration length");
        bool sysOk = true, usrOk = true;
        for (int i = 3; i < 7; i++) sysOk &= BitConverter.ToInt32(sys, 4 * i) == 1;
        for (int i = 0; i < 3; i++) usrOk &= BitConverter.ToInt32(usr, 4 * i) == 1;
        State.Journal(string.Format("MESA catacombState={0} identities=0 policy{{system={1} user={2}}}", s1, sysOk ? 1 : 0, usrOk ? 1 : 0));
        if (!sysOk || !usrOk) throw new InvalidOperationException("Touch ID protected policy is not enabled");
    }

    static bool EscPressed() { try { return Console.KeyAvailable && Console.ReadKey(true).Key == ConsoleKey.Escape; } catch (InvalidOperationException) { return false; } }

    static bool InRanges(uint s) { foreach (var r in NoopRanges) if (s >= r[0] && s <= r[1]) return true; return s >= 503; }

    // Runs the event loop after a successful start. Returns "result", "cancelled", "failed", "timeout" or "frozen:<why>".
    static string EnrollLoop(Bio bio, Bridge br, Socket sock, uint uid) {
        var queue = new Queue<object>(bio.Events); bio.Events.Clear();
        DateTime idleSince = DateTime.UtcNow, started = DateTime.UtcNow; bool cancelRequested = false; string resultSeen = null; int lastPct = -1;
        while (true) {
            if (!cancelRequested && EscPressed()) {
                State.Journal("ENROLL user pressed Esc: cancelling");
                byte[] o; long cs = bio.Cmd(0x0C, new byte[0], 0, out o);
                State.Journal("ENROLL cancel status=0x" + ((uint)cs).ToString("x"));
                cancelRequested = true; foreach (var e in bio.Events) queue.Enqueue(e); bio.Events.Clear();
            }
            object ev = queue.Count > 0 ? queue.Dequeue() : br.WaitEvent(sock, 500);
            if (ev == null) {
                if (resultSeen != null && (DateTime.UtcNow - idleSince).TotalSeconds > 3) return "result";
                if ((DateTime.UtcNow - idleSince).TotalSeconds > 90 || (DateTime.UtcNow - started).TotalMinutes > 6) return "frozen:no events for too long";
                continue;
            }
            idleSince = DateTime.UtcNow;
            var l = ev as List<object>;
            if (l == null || l.Count != 5 || Convert.ToInt64(l[0]) != 9 || (uint)Convert.ToInt64(l[1]) != SVC_BRIDGE || !(l[2] is byte[]) || ((byte[])l[2]).Length < 24)
                return "frozen:malformed event " + Show(ev);
            var d = (byte[])l[2];
            ulong reserved = BitConverter.ToUInt64(d, 0); uint env = BitConverter.ToUInt32(d, 8), ver = BitConverter.ToUInt32(d, 12); ulong ts = BitConverter.ToUInt64(d, 16);
            if (reserved != 0 || ts == 0) return "frozen:bad event header";
            if (env == SVC_STATS || env == SVC_SKS) {
                if (env == SVC_SKS && d.Length >= 30) State.Journal(string.Format("ENROLL sks-event uid={0} state=0x{1:x}", BitConverter.ToUInt32(d, 24), BitConverter.ToUInt16(d, 28)));
                continue;
            }
            if (env == SVC_RESULT) {
                resultSeen = string.Format("v{0} len{1} uidField={2}", ver, d.Length - 24, d.Length >= 28 ? BitConverter.ToUInt32(d, 24).ToString() : "-");
                State.Journal("ENROLL result-event " + resultSeen + " (witness only; confirmed by inventory)");
                Console.WriteLine(">>> Enrollment finished. You can lift your finger.");
                continue;
            }
            if ((env != SVC_STATUS && env != SVC_RECOVERY) || (ver != 1 && ver != 2) || d.Length < 40) return string.Format("frozen:unknown envelope 0x{0:x8} v{1}", env, ver);
            uint s = BitConverter.ToUInt32(d, 24);
            if (env == SVC_RECOVERY) { State.Journal("ENROLL sensor-recovery " + s); continue; }
            if (s == 66) return "cancelled";
            if (s == 67) return "failed";
            if (s == 68) return "timeout";
            if (cancelRequested) return "frozen:non-terminal event after cancel (" + s + ")";
            bool cont = false; string msg = null;
            if (s == 63) msg = "Finger detected - hold still.";
            else if (s == 64) msg = "Lift your finger, then touch again.";
            else if (s == 70) cont = true;
            else if (s == 74) msg = "Lift your finger and try again.";
            else if (s == 78 || s == 85 || s == 87 || s == 88 || s == 98) msg = "Try again (status " + s + ").";
            else if (s == 86) msg = "Move your finger slightly to cover more of the sensor.";
            else if (s == 93) msg = "The sensor looks dirty - wipe it and try again.";
            else if (s >= 100 && s <= 355) { int pct = (int)(100 * (s - 100) / 255); cont = true; if (pct != lastPct) { msg = "Progress " + pct + "%"; lastPct = pct; } }
            else if (InRanges(s)) continue;
            else return "frozen:unmapped status " + s;
            if (msg != null) { Console.WriteLine(">>> " + msg); State.Journal("ENROLL status " + s + (msg.StartsWith("Progress") ? " " + msg : "")); }
            if (cont) {
                byte[] o; long cs = bio.Cmd(0x0E, new byte[0], 0, out o);                  // continue: status not authoritative
                foreach (var e in bio.Events) queue.Enqueue(e); bio.Events.Clear();
                if (cs != 0) State.Journal("ENROLL continue status=0x" + ((uint)cs).ToString("x") + " (not authoritative)");
            }
        }
    }

    // Exactly one new user identity, consistent with the global list, on two stable reads.
    static string ConfirmOne(Bio bio, uint uid, uint capacity) {
        string first = null;
        for (int pass = 0; pass < 2; pass++) {
            var user = bio.Must(0x42, bio.UidBytes(), (int)capacity * 20, "identity list");
            var glob = bio.Must(0x51, new byte[0], 400, "global identity list");
            if (user.Length != 20 || BitConverter.ToUInt32(user, 0) != uid) return "NO user records=" + user.Length / 20.0;
            int match = 0;
            for (int i = 0; i + 40 <= glob.Length; i += 40) {
                bool same = true; for (int k = 0; k < 20; k++) same &= glob[i + k] == user[k];
                bool builtin = true; for (int k = 20; k < 40; k++) builtin &= (k == 20 ? (glob[i + k] == 0 || glob[i + k] == 1) : glob[i + k] == 0);
                if (same && builtin) match++;
            }
            if (match != 1 || glob.Length % 40 != 0) return "NO global match=" + match + " len=" + glob.Length;
            string fp;
            using (var h = SHA256.Create()) fp = BitConverter.ToString(h.ComputeHash(user), 0, 8).Replace("-", "").ToLowerInvariant();
            if (pass == 0) first = fp; else if (fp != first) return "NO unstable";
        }
        return "YES identitySha256/64=" + first;
    }

    static int Enroll() {
        const uint uid = 501;
        int rc = 1;
        using (var c = new TcpClient(AddressFamily.InterNetworkV6)) {
            long cv; var br = Connect(c, out cv); var bio = new Bio(br, uid); byte[] o;
            State.Journal("ENROLL-INTENT uid=501 first enrollment (pre-client, activate, Mesa preparation, start 0x03 v2, events, confirm, release; no Catacomb save)");
            if (!Preclient(bio, br, cv, uid)) { State.Journal("STOP: pre-client failed; nothing enrolled"); return 1; }
            string a1 = bio.Snapshot(), a2 = bio.Snapshot();
            State.Journal("INVENTORY-BEFORE " + a1 + (a1 == a2 ? "" : " UNSTABLE"));
            if (a1 != a2 || !a1.Contains(" user=0:0rec ")) { State.Journal("STOP: inventory unstable or user already enrolled"); return 1; }

            byte[] kb = State.Unprotect("user.kb.dpapi"), secret = State.Unprotect("activation-secret.dpapi");
            Sep.ActResult ar;
            try { ar = Sep.Activate(kb, secret, State.BagUuid(), uid); }
            finally { Array.Clear(kb, 0, kb.Length); Array.Clear(secret, 0, secret.Length); }
            State.Journal(ar.Line);
            if (ar.Live != 1) { State.Journal("STOP: activation did not leave an enrollment context; nothing enrolled"); return 1; }
            var req = new byte[68]; bool active = false;
            try {
                PrepareSensor(bio, br, uid);
                uint capacity = DaemonInfo(bio)[1];
                BitConverter.GetBytes(uid).CopyTo(req, 4); BitConverter.GetBytes(16u).CopyTo(req, 12); ar.Target.CopyTo(req, 16);
                Console.WriteLine();
                Console.WriteLine(">>> Place your finger on the Touch ID button (top right of the keyboard). Lift and touch again when asked.");
                Console.WriteLine(">>> Press Esc to cancel.");
                State.Journal("ENROLL start-intent (0x03 v2, 68 B, mode 0, built-in group)");
                long ss = bio.Cmd(0x03, req, 0, out o, 2, 0);
                Array.Clear(req, 0, req.Length); Array.Clear(ar.Target, 0, 16);
                State.Journal("ENROLL start status=0x" + ((uint)ss).ToString("x") + " queuedEvents=" + bio.Events.Count);
                if (ss != 0) { State.Journal("STOP: start rejected; nothing enrolled"); return 1; }
                active = true;
                string outcome = EnrollLoop(bio, br, c.Client, uid);
                State.Journal("ENROLL outcome=" + outcome);
                active = false;
                if (outcome.StartsWith("frozen")) {
                    long cs = bio.Cmd(0x0C, new byte[0], 0, out o);
                    State.Journal("ENROLL safety cancel status=0x" + ((uint)cs).ToString("x"));
                }
                string conf = ConfirmOne(bio, uid, capacity);
                State.Journal("ENROLL confirmed=" + conf);
                string after = bio.Snapshot();
                State.Journal("INVENTORY-AFTER " + after);
                rc = conf.StartsWith("YES") ? 0 : 1;
            } finally {
                Array.Clear(req, 0, req.Length); Array.Clear(ar.Target, 0, 16);
                if (active) { try { byte[] co; long cs = bio.Cmd(0x0C, new byte[0], 0, out co); State.Journal("ENROLL cleanup cancel status=0x" + ((uint)cs).ToString("x")); } catch (Exception ce) { State.Journal("ENROLL cleanup cancel failed: " + ce.Message); } }
                State.Journal(Sep.Release());
                State.Journal("SERVICE-EVENTS pending=" + bio.Events.Count);
            }
        }
        if (rc == 0) {
            Console.WriteLine(">>> One fingerprint is enrolled in the Secure Enclave. It is NOT saved yet: a full power-off removes it until step 4e-4 saves it.");
        }
        return rc;
    }

    // ---------------- step 4e-4: Catacomb save (t2touch enrollment-persistence order) ----------------
    static byte[] Descriptor(uint userId) { var d = new byte[24]; BitConverter.GetBytes(userId).CopyTo(d, 0); return d; }   // <II16s>: user, group 0, zero UUID

    static string Sha(byte[] b) { using (var h = SHA256.Create()) return BitConverter.ToString(h.ComputeHash(b)).Replace("-", "").ToLowerInvariant(); }

    // 0x3C records -> (component, state); exactly one master and one 501 record expected.
    static Dictionary<uint, uint> CatacombStates(Bio bio) {
        byte[] o; long st = bio.Cmd(0x3C, new byte[0], 4096, out o);
        if (st != 0 || o.Length % 8 != 0) throw new InvalidOperationException("Catacomb state read failed: 0x" + ((uint)st).ToString("x"));
        var m = new Dictionary<uint, uint>();
        for (int i = 0; i < o.Length; i += 8) { uint c = BitConverter.ToUInt32(o, i); if (m.ContainsKey(c)) throw new InvalidDataException("repeated component"); m[c] = BitConverter.ToUInt32(o, i + 4); }
        return m;
    }

    static string StatesText(Dictionary<uint, uint> m) { return string.Join(",", m.Select(kv => (kv.Key == 0xFFFFFFFFu ? "master" : kv.Key.ToString()) + "=0x" + kv.Value.ToString("x"))); }

    static string StagePath(string name) { return Path.Combine(State.Dir, name + ".dpapi.staged"); }
    static void WriteStaged(string name, byte[] data) {
        var enc = ProtectedData.Protect(data, null, DataProtectionScope.LocalMachine);
        using (var f = new FileStream(StagePath(name), FileMode.CreateNew, FileAccess.Write, FileShare.None, 4096, FileOptions.WriteThrough)) { f.Write(enc, 0, enc.Length); f.Flush(true); }
    }
    static void Commit(string name) { File.Move(StagePath(name), Path.Combine(State.Dir, name + ".dpapi")); }

    // Export one component: 0x3D prepare (ver 2) -> length, 0x3E complete (ver 2) -> secure blob of exactly that length.
    static byte[] Export(Bio bio, uint component, string label) {
        byte[] o; var d = Descriptor(component);
        long st = bio.Cmd(0x3D, d, 4, out o, 2, 0);
        if (st != 0 || o.Length != 4) throw new InvalidOperationException(label + " prepare failed: status 0x" + ((uint)st).ToString("x") + " len " + o.Length);
        uint len = BitConverter.ToUInt32(o, 0);
        if (len == 0 || len > 1024 * 1024) throw new InvalidDataException(label + " prepared length invalid: " + len);
        byte[] blob; st = bio.Cmd(0x3E, d, (int)len, out blob, 2, 0);
        if (st != 0 || blob.Length != len) throw new InvalidOperationException(label + " complete failed: status 0x" + ((uint)st).ToString("x") + " len " + blob.Length + "/" + len);
        State.Journal(string.Format("SAVE {0} exported len={1} sha256={2}", label, len, Sha(blob)));
        return blob;
    }

    static void Confirm(Bio bio, uint component, string label) {
        byte[] o; State.Journal("SAVE " + label + " confirm-intent (0x3F, no inverse)");
        long st = bio.Cmd(0x3F, Descriptor(component), 0, out o, 2, 0);
        State.Journal(string.Format("SAVE {0} confirm status=0x{1:x} outLen={2}", label, (uint)st, o.Length));
        if (st != 0 || o.Length != 0) throw new InvalidOperationException(label + " confirm failed");
    }

    static int Save() {
        const uint uid = 501, master = 0xFFFFFFFFu;
        string userName = "user_" + uid.ToString("x8") + ".cat", masterName = "master.cat", hrlbName = "biolockout.cat";
        foreach (var n in new[] { userName, masterName, hrlbName })
            if (File.Exists(Path.Combine(State.Dir, n + ".dpapi")) || File.Exists(StagePath(n))) { Console.Error.WriteLine("ABORT: " + n + " already exists; this first-save path never overwrites"); return 3; }
        var fpm = Regex.Matches(File.ReadAllText(State.JournalPath), "ENROLL confirmed=YES identitySha256/64=([0-9a-f]{16})");
        if (fpm.Count == 0) { Console.Error.WriteLine("ABORT: no confirmed enrollment in the journal"); return 3; }
        string wantFp = fpm[fpm.Count - 1].Groups[1].Value;
        using (var c = new TcpClient(AddressFamily.InterNetworkV6)) {
            long cv; var br = Connect(c, out cv); var bio = new Bio(br, uid);
            // Existing user: protocol query, then client version. NO 0x31 (it would hide the enrolled identity, D206).
            long ps = 0; byte[] po = new byte[0];
            for (int i = 0; i < 3 && po.Length != 4; i++) ps = bio.Cmd(0x01, new byte[0], 4, out po);
            var set = br.Request(new List<object> { 10L, cv }, bio.Events) as List<object>;
            State.Journal(string.Format("SAVE-PRECLIENT 0x01 status=0x{0:x} outLen={1} setClientVersion({2}) -> {3}", (uint)ps, po.Length, cv, Show(set)));
            if (po.Length != 4 || set == null || set.Count != 1 || Convert.ToInt64(set[0]) != 0) return 1;

            uint capacity = DaemonInfo(bio)[1];
            string conf = ConfirmOne(bio, uid, capacity);
            var s1 = CatacombStates(bio); var s2 = CatacombStates(bio);
            State.Journal("SAVE-PRECHECK identity=" + conf + " expected=" + wantFp + " catacomb=" + StatesText(s1) + (StatesText(s1) == StatesText(s2) ? "" : " UNSTABLE second=" + StatesText(s2)));
            if (!conf.StartsWith("YES") || !conf.EndsWith(wantFp)) { State.Journal("STOP: live identity does not match the confirmed enrollment; nothing saved"); return 1; }
            if (StatesText(s1) != StatesText(s2) || s1.Count != 2 || !s1.ContainsKey(master) || !s1.ContainsKey(uid) || (s1[uid] & 4) == 0 || (s1[uid] & 3) != 3 || (s1[master] & 3) != 3) {
                State.Journal("STOP: Catacomb state is not {master, user 501 dirty}; nothing saved"); return 1;
            }
            State.Journal("SAVE-INTENT user 501 then master (prepare/complete v2), user confirm, host commit, master confirm, then 0x4A BioLockout");

            byte[] ub = null, mb = null, hb = null;
            try {
                ub = Export(bio, uid, "user");
                WriteStaged(userName, ub);
                State.Journal("SAVE user staged");
                Confirm(bio, uid, "user");                                  // early confirm (not the last of the batch)
                mb = Export(bio, master, "master");
                WriteStaged(masterName, mb);
                State.Journal("SAVE master staged");
                Commit(userName); Commit(masterName);
                State.Journal(string.Format("SAVE host-committed user.sha256={0} master.sha256={1}", Sha(ub), Sha(mb)));
                Confirm(bio, master, "master");                             // final confirm, after the host commit
                long hs = bio.Cmd(0x4A, new byte[0], 0x1000, out hb);
                State.Journal(string.Format("SAVE biolockout status=0x{0:x} len={1} magic={2}", (uint)hs, hb.Length, hb.Length >= 4 ? Encoding.ASCII.GetString(hb, 0, 4) : "-"));
                if (hs != 0 || hb.Length < 16 || hb.Length > 0x1000 || Encoding.ASCII.GetString(hb, 0, 4) != "HRLB") throw new InvalidOperationException("BioLockout export invalid");
                WriteStaged(hrlbName, hb); Commit(hrlbName);
                State.Journal("SAVE biolockout committed sha256=" + Sha(hb));
            } finally {
                foreach (var b in new[] { ub, mb, hb }) if (b != null) Array.Clear(b, 0, b.Length);
            }

            var r1 = CatacombStates(bio); var r2 = CatacombStates(bio);
            string conf2 = ConfirmOne(bio, uid, capacity);
            bool clean = StatesText(r1) == StatesText(r2) && r1.Count == 2 && (r1[uid] & 4) == 0 && (r1[master] & 4) == 0 && (r1[uid] & 3) == 3 && (r1[master] & 3) == 3;
            State.Journal("SAVE-READBACK catacomb=" + StatesText(r1) + " clean=" + (clean ? "yes" : "NO") + " identity=" + conf2 + " events=" + bio.Events.Count);
            State.Journal("INVENTORY-AFTER-SAVE " + bio.Snapshot());
            return clean && conf2.EndsWith(wantFp) ? 0 : 1;
        }
    }

    // Read-only: protocol query + client version (no 0x31), Catacomb state twice, identity check, inventory.
    static int Status() {
        const uint uid = 501;
        using (var c = new TcpClient(AddressFamily.InterNetworkV6)) {
            long cv; var br = Connect(c, out cv); var bio = new Bio(br, uid);
            long ps = 0; byte[] po = new byte[0];
            for (int i = 0; i < 3 && po.Length != 4; i++) ps = bio.Cmd(0x01, new byte[0], 4, out po);
            var set = br.Request(new List<object> { 10L, cv }, bio.Events) as List<object>;
            State.Journal(string.Format("STATUS-PRECLIENT 0x01 status=0x{0:x} outLen={1} setClientVersion({2}) -> {3}", (uint)ps, po.Length, cv, Show(set)));
            if (set == null || set.Count != 1 || Convert.ToInt64(set[0]) != 0) return 1;
            var s1 = CatacombStates(bio); var s2 = CatacombStates(bio);
            State.Journal("STATUS catacomb=" + StatesText(s1) + (StatesText(s1) == StatesText(s2) ? " stable" : " UNSTABLE second=" + StatesText(s2)));
            byte[] xo; long xs = bio.Cmd(76, new byte[0], 1, out xo, 1, 0);
            State.Journal(string.Format("STATUS isXartAvailable(76) status=0x{0:x} len={1} value={2}", (uint)xs, xo.Length, BitConverter.ToString(xo)));
            byte[] go; long gs = bio.Cmd(0x50, new byte[0], 28 * 10, out go, 1, 0);
            State.Journal(string.Format("STATUS groupCatacombs(0x50) status=0x{0:x} len={1} records={2} data={3}", (uint)gs, go.Length, go.Length / 28, BitConverter.ToString(go)));
            foreach (uint u in new[] { 0xFFFFFFFFu, uid })
                foreach (var q in new[] { new[] { 0x38, 16 }, new[] { 0x3A, 33 }, new[] { 0x27, 4 } }) {
                    byte[] qo; long qs = bio.Cmd(q[0], BitConverter.GetBytes(u), q[1], out qo, 1, 0);
                    State.Journal(string.Format("STATUS uid=0x{0:x} cmd=0x{1:x} status=0x{2:x} len={3} {4}", u, q[0], (uint)qs, qo.Length,
                        q[0] == 0x27 ? "data=" + BitConverter.ToString(qo) : (qo.Length > 0 ? "byte0=" + qo[0] + " sha256/64=" + Sha(qo).Substring(0, 16) : "")));
                }
            State.Journal("STATUS identity=" + ConfirmOne(bio, uid, DaemonInfo(bio)[1]));
            State.Journal("STATUS inventory " + bio.Snapshot() + " events=" + bio.Events.Count);
            return 0;
        }
    }

    // Resume after a proven early user confirm (t2touch recovery rule): the staged user blob must match the
    // journal, and a fresh stable read must show the user clean (0x3) with the master still dirty (0x7).
    // Then master prepare/complete (one attempt), host commit of both, master confirm, 0x4A BioLockout.
    static int SaveResume() {
        const uint uid = 501, master = 0xFFFFFFFFu;
        string userName = "user_" + uid.ToString("x8") + ".cat", masterName = "master.cat", hrlbName = "biolockout.cat";
        string journal = File.ReadAllText(State.JournalPath);
        var um = Regex.Matches(journal, "SAVE user exported len=(\\d+) sha256=([0-9a-f]{64})");
        if (um.Count == 0 || !journal.Contains("SAVE user confirm status=0x0 outLen=0")) { Console.Error.WriteLine("ABORT: journal does not show a confirmed user export"); return 3; }
        string wantUserSha = um[um.Count - 1].Groups[2].Value;
        var fpm = Regex.Matches(journal, "ENROLL confirmed=YES identitySha256/64=([0-9a-f]{16})");
        string wantFp = fpm[fpm.Count - 1].Groups[1].Value;
        if (!File.Exists(StagePath(userName)) || File.Exists(Path.Combine(State.Dir, userName + ".dpapi"))) { Console.Error.WriteLine("ABORT: expected exactly one staged user file"); return 3; }
        foreach (var n in new[] { masterName, hrlbName })
            if (File.Exists(Path.Combine(State.Dir, n + ".dpapi")) || File.Exists(StagePath(n))) { Console.Error.WriteLine("ABORT: " + n + " already exists"); return 3; }
        byte[] staged = ProtectedData.Unprotect(File.ReadAllBytes(StagePath(userName)), null, DataProtectionScope.LocalMachine);
        string stagedSha = Sha(staged); Array.Clear(staged, 0, staged.Length);
        if (stagedSha != wantUserSha) { Console.Error.WriteLine("ABORT: staged user blob does not match the journal"); return 3; }

        using (var c = new TcpClient(AddressFamily.InterNetworkV6)) {
            long cv; var br = Connect(c, out cv); var bio = new Bio(br, uid);
            long ps = 0; byte[] po = new byte[0];
            for (int i = 0; i < 3 && po.Length != 4; i++) ps = bio.Cmd(0x01, new byte[0], 4, out po);
            var set = br.Request(new List<object> { 10L, cv }, bio.Events) as List<object>;
            State.Journal(string.Format("RESUME-PRECLIENT 0x01 status=0x{0:x} outLen={1} setClientVersion({2}) -> {3}", (uint)ps, po.Length, cv, Show(set)));
            if (po.Length != 4 || set == null || set.Count != 1 || Convert.ToInt64(set[0]) != 0) return 1;
            uint capacity = DaemonInfo(bio)[1];
            string conf = ConfirmOne(bio, uid, capacity);
            var s1 = CatacombStates(bio); var s2 = CatacombStates(bio);
            State.Journal("RESUME-PRECHECK stagedUser=match identity=" + conf + " catacomb=" + StatesText(s1) + (StatesText(s1) == StatesText(s2) ? " stable" : " UNSTABLE"));
            if (!conf.EndsWith(wantFp) || StatesText(s1) != StatesText(s2) || s1.Count != 2 || !s1.ContainsKey(master) || !s1.ContainsKey(uid) || s1[uid] != 0x3 || s1[master] != 0x7) {
                State.Journal("STOP: not the proven early-confirm state {user 0x3, master 0x7}; nothing sent"); return 1;
            }
            State.Journal("RESUME-INTENT master prepare/complete (one attempt), host commit user+master, master confirm, 0x4A BioLockout");
            byte[] mb = null, hb = null;
            try {
                mb = Export(bio, master, "master");
                WriteStaged(masterName, mb);
                State.Journal("SAVE master staged");
                Commit(userName); Commit(masterName);
                State.Journal(string.Format("SAVE host-committed user.sha256={0} master.sha256={1}", wantUserSha, Sha(mb)));
                Confirm(bio, master, "master");
                long hs = bio.Cmd(0x4A, new byte[0], 0x1000, out hb);
                State.Journal(string.Format("SAVE biolockout status=0x{0:x} len={1} magic={2}", (uint)hs, hb.Length, hb.Length >= 4 ? Encoding.ASCII.GetString(hb, 0, 4) : "-"));
                if (hs != 0 || hb.Length < 16 || hb.Length > 0x1000 || Encoding.ASCII.GetString(hb, 0, 4) != "HRLB") throw new InvalidOperationException("BioLockout export invalid");
                WriteStaged(hrlbName, hb); Commit(hrlbName);
                State.Journal("SAVE biolockout committed sha256=" + Sha(hb));
            } finally {
                foreach (var b in new[] { mb, hb }) if (b != null) Array.Clear(b, 0, b.Length);
            }
            var r1 = CatacombStates(bio); var r2 = CatacombStates(bio);
            string conf2 = ConfirmOne(bio, uid, capacity);
            bool clean = StatesText(r1) == StatesText(r2) && r1.Count == 2 && r1[uid] == 0x3 && r1[master] == 0x3;
            State.Journal("SAVE-READBACK catacomb=" + StatesText(r1) + " clean=" + (clean ? "yes" : "NO") + " identity=" + conf2 + " events=" + bio.Events.Count);
            State.Journal("INVENTORY-AFTER-SAVE " + bio.Snapshot());
            return clean && conf2.EndsWith(wantFp) ? 0 : 1;
        }
    }

    // Read-only: list RemoteXPC services advertised by the T2 (RSD handshake only; connects to nothing else).
    static int Services() {
        var peer = IPAddress.Parse("fe80::aede:48ff:fe33:4455"); peer.ScopeId = NcmScope();
        var info = Rsd.PeerInfo(peer, 59602);
        foreach (var kv in info) if (!(kv.Value is SortedDictionary<string, object>)) Console.WriteLine("{0} = {1}", kv.Key, Convert.ToString(kv.Value));
        var svcs = info["Services"] as SortedDictionary<string, object>;
        foreach (var kv in svcs) {
            var d = kv.Value as SortedDictionary<string, object>; var extra = new List<string>();
            if (d != null) foreach (var e in d) extra.Add(e.Key + "=" + (e.Value is SortedDictionary<string, object> ? "{" + string.Join(",", ((SortedDictionary<string, object>)e.Value).Keys) + "}" : Convert.ToString(e.Value)));
            Console.WriteLine("{0}  {1}", kv.Key, string.Join(" ", extra));
        }
        return 0;
    }

    // Step 4e-7 probes in the proven state {user 0x3, master 0x7}: (a) 0x4A BioLockout export only (length/magic/digest
    // logged, bytes wiped, nothing staged); (b) master 0x3D prepare with wire v1 and the 4-byte descriptor. A successful
    // prepare is NOT followed by complete or confirm here. No 0x31.
    static int ProbeMaster() {
        const uint uid = 501, master = 0xFFFFFFFFu;
        using (var c = new TcpClient(AddressFamily.InterNetworkV6)) {
            long cv; var br = Connect(c, out cv); var bio = new Bio(br, uid);
            long ps = 0; byte[] po = new byte[0];
            for (int i = 0; i < 3 && po.Length != 4; i++) ps = bio.Cmd(0x01, new byte[0], 4, out po);
            var set = br.Request(new List<object> { 10L, cv }, bio.Events) as List<object>;
            if (po.Length != 4 || set == null || set.Count != 1 || Convert.ToInt64(set[0]) != 0) return 1;
            var s1 = CatacombStates(bio); var s2 = CatacombStates(bio);
            State.Journal("PROBE-MASTER precheck catacomb=" + StatesText(s1));
            if (StatesText(s1) != StatesText(s2) || s1.Count != 2 || s1[uid] != 0x3 || s1[master] != 0x7) { State.Journal("STOP: not {user 0x3, master 0x7}; nothing sent"); return 1; }
            byte[] hb; long hs = bio.Cmd(0x4A, new byte[0], 0x1000, out hb, 1, 0);
            State.Journal(string.Format("PROBE-MASTER 0x4A status=0x{0:x} len={1} magic={2} sha256/64={3}", (uint)hs, hb.Length,
                hb.Length >= 4 ? Encoding.ASCII.GetString(hb, 0, 4) : "-", hb.Length > 0 ? Sha(hb).Substring(0, 16) : "-"));
            Array.Clear(hb, 0, hb.Length);
            byte[] o; long st = bio.Cmd(0x3D, BitConverter.GetBytes(master), 4, out o, 1, 0);
            State.Journal(string.Format("PROBE-MASTER 0x3D v1 desc4 status=0x{0:x} len={1} value={2}", (uint)st, o.Length, o.Length == 4 ? BitConverter.ToUInt32(o, 0).ToString() : "-"));
            var r1 = CatacombStates(bio);
            State.Journal("PROBE-MASTER after catacomb=" + StatesText(r1) + " events=" + bio.Events.Count);
            return 0;
        }
    }

    // Step 4f-0: verify-only match (MatchMode 0x04 v1, 68-byte header: flags 0, no credential set, then the user's
    // 20-byte identity records). No 0x31, no keybag token, no Catacomb change. Loops for several touches.
    static int MatchTest(int tries, uint flags) {
        const uint uid = 501;
        using (var c = new TcpClient(AddressFamily.InterNetworkV6)) {
            long cv; var br = Connect(c, out cv); var bio = new Bio(br, uid);
            long ps = 0; byte[] po = new byte[0];
            for (int i = 0; i < 3 && po.Length != 4; i++) ps = bio.Cmd(0x01, new byte[0], 4, out po);
            var set = br.Request(new List<object> { 10L, cv }, bio.Events) as List<object>;
            if (po.Length != 4 || set == null || set.Count != 1 || Convert.ToInt64(set[0]) != 0) return 1;
            var r = bio.Must(0x53, new byte[0], 1, "sensor readiness");
            if (r.Length != 1 || r[0] != 1) throw new InvalidOperationException("sensor not ready");
            long st = -1; byte[] o;
            for (int i = 0; i < 3 && st != 0; i++) st = bio.Cmd(0x02, new byte[0], 0, out o, 1, 2);
            if (st != 0) throw new InvalidOperationException("sensor reset failed");
            var di = DaemonInfo(bio);
            if (di[2] == 0) {
                byte[] blob = null; int source = 0;
                foreach (var m in new[] { new[] { 11, 3 }, new[] { 5, 2 } }) {
                    var rep = br.Request(new List<object> { (long)m[0] }, bio.Events) as List<object>;
                    if (rep != null && rep.Count == 1 && rep[0] is byte[] && ((byte[])rep[0]).Length > 0) { blob = (byte[])rep[0]; source = m[1]; break; }
                }
                if (blob == null || bio.Cmd(0x20, blob, 0, out o, 1, source) != 0) throw new InvalidOperationException("calibration load failed");
            }
            bio.Must(0x0C, new byte[0], 0, "residual-operation cancel");
            var ids = bio.Must(0x42, bio.UidBytes(), (int)di[1] * 20, "identity list");
            if (ids.Length == 0 || ids.Length % 20 != 0) { State.Journal("MATCH STOP: user has no identities in the SEP"); return 1; }
            // t2touch's match preparation: device list, display on (0x14 value 1), system awake (0x57 value 0).
            long ds = bio.Cmd(0x52, new byte[0], 0x108, out o, 1, 0);
            long dsp = bio.Cmd(0x14, new byte[0], 0, out o, 1, 1);
            long aw = bio.Cmd(0x57, new byte[0], 0, out o, 1, 0);
            State.Journal(string.Format("MATCH prep deviceList=0x{0:x} displayOn=0x{1:x} systemAwake=0x{2:x} flags={3}", (uint)ds, (uint)dsp, (uint)aw, flags));
            if (dsp != 0 || aw != 0) return 1;
            int results = 0, matched = 0;
            var sock = c.Client;
            for (int t = 0; t < tries; t++) {
                var init = new byte[68];                                              // match_init v1: flags, user ID, 60 reserved
                BitConverter.GetBytes(flags).CopyTo(init, 0);                         // 1 = match for unlock, 0 = plain verify; all identities
                BitConverter.GetBytes(uid).CopyTo(init, 4);
                bio.Events.Clear();
                br.Notify(new List<object> { 12L, true });                              // hold the bridgeOS activity transaction
                st = bio.Cmd(0x04, init, 0, out o, 1, 0);
                State.Journal(string.Format("MATCH try {0} start status=0x{1:x} identities={2}", t + 1, (uint)st, ids.Length / 20));
                if (st != 0) { br.Notify(new List<object> { 12L, false }); return 1; }
                Console.WriteLine(">>> Touch the sensor (try {0} of {1}). Esc to stop.", t + 1, tries);
                var queue = new Queue<object>(bio.Events); bio.Events.Clear();
                DateTime idle = DateTime.UtcNow; string outcome = null;
                while (outcome == null) {
                    if (EscPressed()) { outcome = "stopped"; break; }
                    object ev = queue.Count > 0 ? queue.Dequeue() : br.WaitEvent(sock, 500);
                    if (ev == null) { if ((DateTime.UtcNow - idle).TotalSeconds > 30) outcome = "timeout"; continue; }
                    idle = DateTime.UtcNow;
                    var l = ev as List<object>;
                    if (l == null || l.Count != 5 || !(l[2] is byte[]) || ((byte[])l[2]).Length < 24) { outcome = "malformed"; break; }
                    var d = (byte[])l[2]; uint env = BitConverter.ToUInt32(d, 8);
                    if (env != 0xE3FF8001u && env != 0xE3FF8002u) State.Journal(string.Format("MATCH try {0} other-event 0x{1:x8} v{2} len={3}", t + 1, env, BitConverter.ToUInt32(d, 12), d.Length - 24));
                    if (env == 0xE3FF8002u) {
                        // 16-byte status/length prefix, then the result: identity record first (signed user ID -1 = no match),
                        // flags at +0x14 (0x200 = ignored, low nibble = no-match reason).
                        const int R = 24 + 16; bool hit = false; string why = "short";
                        if (d.Length >= R + 0x18 && BitConverter.ToUInt32(d, 24) == 0) {
                            int who = BitConverter.ToInt32(d, R); uint fl = BitConverter.ToUInt32(d, R + 0x14);
                            bool same = false;
                            for (int k = 0; k + 20 <= ids.Length && !same; k += 20) { bool s2 = true; for (int q = 0; q < 20; q++) s2 &= d[R + q] == ids[k + q]; same = s2; }
                            hit = who == (int)uid && same && (fl & 0x200) == 0;
                            why = who == -1 ? "no-match reason=" + (fl & 0xF) : "user=" + who + " record=" + (same ? "enrolled" : "other") + ((fl & 0x200) != 0 ? " ignored" : "");
                        }
                        outcome = hit ? "MATCH" : "NO-MATCH";
                        State.Journal(string.Format("MATCH try {0} result-event v{1} len={2} {3} -> {4}", t + 1, BitConverter.ToUInt32(d, 12), d.Length - 24, why, outcome));
                    } else if (env == 0xE3FF8001u && d.Length >= 28) {
                        uint s = BitConverter.ToUInt32(d, 24);
                        State.Journal(string.Format("MATCH try {0} status {1}", t + 1, s));
                        if (s == 63) Console.WriteLine(">>> Finger detected.");
                        else if (s == 64) Console.WriteLine(">>> Finger lifted.");
                    }
                }
                Console.WriteLine(">>> Try {0}: {1}", t + 1, outcome);
                State.Journal(string.Format("MATCH try {0} outcome={1}", t + 1, outcome));
                if (outcome == "MATCH") matched++; if (outcome == "MATCH" || outcome == "NO-MATCH") results++;
                bio.Cmd(0x0C, new byte[0], 0, out o);
                br.Notify(new List<object> { 12L, false });                             // release the transaction
                // drain the cancel's events briefly
                for (int k = 0; k < 6; k++) { var e = br.WaitEvent(sock, 300); if (e == null) break; }
                if (outcome == "stopped" || outcome == "malformed") break;
            }
            State.Journal(string.Format("MATCH summary tries={0} results={1} matched={2}", tries, results, matched));
            return 0;
        }
    }

    // Per-boot unlock (for the startup task, runs as SYSTEM): load the saved keybag, bind -501, unlock with the
    // activation secret, release the temporary contexts. Needs driver gates EnableTransport=1 and EnableActivate=1.
    static int Unlock() {
        const uint uid = 501;
        byte[] kb = State.Unprotect("user.kb.dpapi"), secret = State.Unprotect("activation-secret.dpapi");
        Sep.ActResult ar;
        try { ar = Sep.Activate(kb, secret, State.BagUuid(), uid); }
        finally { Array.Clear(kb, 0, kb.Length); Array.Clear(secret, 0, secret.Length); }
        State.Journal("BOOT-UNLOCK " + ar.Line);
        if (ar.Live == 1) State.Journal("BOOT-UNLOCK " + Sep.Release());
        return (ar.Code == 0 || ar.Code == 0xBA5E0061u) ? 0 : 1;            // 0xBA5E0061: already unlocked this boot (one per boot)
    }

    static int Main(string[] args) {
        if (args.Length == 1 && args[0] == "services") return Services();
        if (args.Length == 1 && args[0] == "unlock") {
            try { return Unlock(); }
            catch (Exception e) { try { State.Journal("BOOT-UNLOCK ERROR " + e.GetType().Name + ": " + e.Message); } catch { Console.WriteLine("ERROR " + e); } return 2; }
        }
        if ((args.Length == 2 || args.Length == 3) && args[0] == "match") {
            try { return MatchTest(int.Parse(args[1]), args.Length == 3 ? uint.Parse(args[2]) : 1u); }
            catch (Exception e) { try { State.Journal("ERROR " + e.GetType().Name + ": " + e.Message); } catch { Console.WriteLine("ERROR " + e); } return 2; }
        }
        if (args.Length == 1 && args[0] == "probe-master") {
            try { return ProbeMaster(); }
            catch (Exception e) { try { State.Journal("ERROR " + e.GetType().Name + ": " + e.Message); } catch { Console.WriteLine("ERROR " + e); } return 2; }
        }
        if (args.Length == 1 && args[0] == "save-resume") {
            try { return SaveResume(); }
            catch (Exception e) { try { State.Journal("ERROR " + e.GetType().Name + ": " + e.Message); } catch { Console.WriteLine("ERROR " + e); } return 2; }
        }
        if (args.Length == 1 && args[0] == "status") {
            try { return Status(); }
            catch (Exception e) { try { State.Journal("ERROR " + e.GetType().Name + ": " + e.Message); } catch { Console.WriteLine("ERROR " + e); } return 2; }
        }
        if (args.Length == 1 && args[0] == "save") {
            try { return Save(); }
            catch (Exception e) { try { State.Journal("ERROR " + e.GetType().Name + ": " + e.Message); } catch { Console.WriteLine("ERROR " + e); } return 2; }
        }
        if (args.Length == 1 && args[0] == "enroll") {
            try { return Enroll(); }
            catch (Exception e) { try { State.Journal("ERROR " + e.GetType().Name + ": " + e.Message); } catch { Console.WriteLine("ERROR " + e); } return 2; }
        }
        if (args.Length == 1 && args[0] == "inventory") {
            try { return Inventory(); }
            catch (Exception e) { try { State.Journal("ERROR " + e.GetType().Name + ": " + e.Message); } catch { Console.WriteLine("ERROR " + e); } return 2; }
        }
        Console.Error.WriteLine("usage: T2TouchIdTool inventory|enroll|save   (run elevated; inventory/enroll need the transport + activation gates)");
        return 2;
    }
}
