// KI Ultimate NX Setup: makes KI Ultimate NX (the Nintendo Switch homebrew port of KI Ultimate) on a Windows PC from the
// player's own MAME files, in one go, and writes it straight onto the SD card.
//   1. KI Ultimate's own setup (KI.Ultimate.Setup.exe of the game version the port is made for, downloaded from
//      github.com/BranchUnknown/ki-ultimate and checked against the SHA-256 in the signed release/windows.json) runs
//      silently into the work folder and builds the game's data from the MAME files (30 to 90 minutes the first time;
//      it continues where it stopped). chdman.exe (from MAME 0.221, GPL-2.0-or-later) is carried inside this program
//      for it. Or: a KI Ultimate install of that version the player already has is used as it is.
//   2. The port's files and the packager (lib/nxpack.mjs with the installer page's own build code) come from the
//      installer's repository, each checked against windows.json, which is signed with the port's update key.
//   3. The packager, run by the Node.js that KI Ultimate's setup uses, writes switch/ki-ultimate/ onto the SD card (or into
//      a folder, or a zip), compiling the KI1 and KI2 arcade programs for the Switch on the way. Files already on the card
//      with the same bytes are not written again, so running setup again only rewrites what changed.
// Command line (testing): /base=<URL of the installer site, ending in /> /nosig (only with /base) /work=<folder>
// Build: installer/windows/build.sh (Mono's mcs; C# 5 and .NET Framework 4.5, which every Windows 10 / 11 PC has).
// The MAME file checks, the folder guesses, Q() and the Node.js download follow KI Ultimate's own tools/installer/Setup.cs
// (MIT, BranchUnknown / KI Ultimate contributors).
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Net.Cache;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows.Forms;

namespace KIUltimateNXSetup
{
    // ------------------------------------------------------------------------------------------------ release/windows.json
    class FileEntry { public string Path; public long Size; public string Sha256; }

    class Info
    {
        public string GameVersion, PortVersion, UpstreamUrl, UpstreamSha256;
        public long UpstreamSize;
        public List<FileEntry> Files = new List<FileEntry>();

        public static Info Parse(byte[] json)
        {
            JavaScriptSerializer js = new JavaScriptSerializer { MaxJsonLength = int.MaxValue };
            Dictionary<string, object> d = (Dictionary<string, object>)js.DeserializeObject(Encoding.UTF8.GetString(json));
            if (Convert.ToInt32(d["format"]) != 1) throw new Exception("This setup program is too old for the current release: download the new one.");
            Dictionary<string, object> up = (Dictionary<string, object>)d["upstream"];
            Info i = new Info
            {
                GameVersion = (string)d["game_version"], PortVersion = (string)d["port_version"],
                UpstreamUrl = (string)up["url"], UpstreamSha256 = (string)up["sha256"], UpstreamSize = Convert.ToInt64(up["size"])
            };
            foreach (object o in (object[])d["files"])
            {
                Dictionary<string, object> f = (Dictionary<string, object>)o;
                string p = (string)f["path"];
                if (p.Split('/').Any(s => s.Length == 0 || s == "." || s == "..")) throw new Exception("windows.json: a bad path (" + p + ")");
                i.Files.Add(new FileEntry { Path = p, Size = Convert.ToInt64(f["size"]), Sha256 = (string)f["sha256"] });
            }
            if (!i.UpstreamUrl.StartsWith("https://github.com/BranchUnknown/ki-ultimate/releases/download/")) throw new Exception("windows.json: an unexpected KI Ultimate download (" + i.UpstreamUrl + ")");
            return i;
        }
    }

    // ------------------------------------------------------------------------------------------------ downloads
    static class Net
    {
        public static string Base = "https://raw.githubusercontent.com/Thorhax/KI-Ultimate-NX-Installer/main/";
        // the port's update key (js/update.js KEY_): ECDSA P-256, uncompressed point
        const string Key = "BNuC2YhKQUXTtiSMx6/zp81ttMn+PwrRo1rsksCfJHMvHAXjxsjnq8b98vyafCKl+z6R7Q1J3vg+hwMov4L6gYA=";

        static Net()
        {
            try { ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072 | (SecurityProtocolType)12288; }   // TLS 1.2 / 1.3
            catch (NotSupportedException) { ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072; }
        }

        public static string Url(string path) { return Base + string.Join("/", path.Split('/').Select(s => Uri.EscapeDataString(s))); }

        static HttpWebRequest Req(string url)
        {
            HttpWebRequest r = (HttpWebRequest)WebRequest.Create(url);
            r.UserAgent = "KI-Ultimate-NX-Setup"; r.Timeout = 60000; r.ReadWriteTimeout = 120000; r.AllowAutoRedirect = true;
            r.CachePolicy = new HttpRequestCachePolicy(HttpRequestCacheLevel.NoCacheNoStore);
            return r;
        }

        public static byte[] Bytes(string url)
        {
            using (WebResponse rs = Req(url).GetResponse())
            using (Stream s = rs.GetResponseStream())
            using (MemoryStream m = new MemoryStream()) { s.CopyTo(m); return m.ToArray(); }
        }

        public static string Hex(byte[] b) { StringBuilder s = new StringBuilder(); foreach (byte x in b) s.Append(x.ToString("x2")); return s.ToString(); }

        public static string Sha256File(string p)
        {
            using (SHA256 h = SHA256.Create()) using (FileStream f = new FileStream(p, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20)) return Hex(h.ComputeHash(f));
        }

        public static bool Have(string dest, long size, string sha)
        {
            try { return File.Exists(dest) && new FileInfo(dest).Length == size && Sha256File(dest) == sha; } catch { return false; }
        }

        // url -> dest (through dest.part), checked against size and sha256
        public static void Download(string url, string dest, long size, string sha, Action<long> onBytes, Func<bool> cancelled)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(dest));
            string part = dest + ".part"; string got;
            using (WebResponse rs = Req(url).GetResponse())
            using (Stream s = rs.GetResponseStream())
            using (FileStream f = File.Create(part))
            using (SHA256 h = SHA256.Create())
            {
                byte[] b = new byte[1 << 16]; int n;
                while ((n = s.Read(b, 0, b.Length)) > 0)
                {
                    if (cancelled()) throw new OperationCanceledException();
                    f.Write(b, 0, n); h.TransformBlock(b, 0, n, null, 0); onBytes(n);
                }
                h.TransformFinalBlock(b, 0, 0); got = Hex(h.Hash);
            }
            if (new FileInfo(part).Length != size || got != sha)
            {
                try { File.Delete(part); } catch { }
                throw new Exception("A download did not match what it should be (" + url + "). Check the internet connection and run setup again.");
            }
            if (File.Exists(dest)) File.Delete(dest);
            File.Move(part, dest);
        }

        // signature: base64 r || s (32 bytes each) over the exact bytes, as make_release.py / make_windows.py make it
        public static bool Verify(byte[] data, string sigB64)
        {
            byte[] pub = Convert.FromBase64String(Key), sig = Convert.FromBase64String(sigB64.Trim());
            byte[] blob = new byte[8 + 64];
            BitConverter.GetBytes(0x31534345).CopyTo(blob, 0);   // BCRYPT_ECDSA_PUBLIC_P256_MAGIC ("ECS1")
            BitConverter.GetBytes(32).CopyTo(blob, 4);
            Array.Copy(pub, 1, blob, 8, 64);
            using (CngKey k = CngKey.Import(blob, CngKeyBlobFormat.EccPublicBlob))
            using (ECDsaCng e = new ECDsaCng(k)) { e.HashAlgorithm = CngAlgorithm.Sha256; return e.VerifyData(data, sig); }
        }

        public static Info LoadInfo(bool checkSig)
        {
            byte[] body = Bytes(Base + "release/windows.json");
            if (checkSig)
            {
                string sig = Encoding.ASCII.GetString(Bytes(Base + "release/windows.json.sig"));
                if (!Verify(body, sig)) throw new Exception("The release's signature is not right, so setup will not use it.");
            }
            return Info.Parse(body);
        }
    }

    // ------------------------------------------------------------------------------------------------ the MAME files
    static class Mame
    {
        public static readonly string[] KinstFiles = { "ki-l15d.u98", "u10-l1", "u11-l1", "u12-l1", "u13-l1", "u33-l1", "u34-l1", "u35-l1", "u36-l1" };
        public static readonly string[] Kinst2Files = { "ki2-l14.u98", "ki2_l1.u10", "ki2_l1.u11", "ki2_l1.u12", "ki2_l1.u13", "ki2_l1.u33", "ki2_l1.u34", "ki2_l1.u35", "ki2_l1.u36" };

        // null = fine, otherwise what is wrong
        public static string CheckZip(string path, string[] files, string what)
        {
            if (string.IsNullOrEmpty(path)) return "not chosen";
            if (!File.Exists(path)) return "file not found";
            try
            {
                using (ZipArchive z = ZipFile.OpenRead(path))
                {
                    Dictionary<string, long> have = new Dictionary<string, long>(StringComparer.OrdinalIgnoreCase);
                    foreach (ZipArchiveEntry e in z.Entries) have[e.FullName] = e.Length;
                    List<string> missing = files.Where(f => !have.ContainsKey(f) || have[f] != 524288).ToList();
                    if (missing.Count > 0) return "not the " + what + " set (missing " + string.Join(", ", missing.Take(3)) + (missing.Count > 3 ? ", ..." : "") + ")";
                }
            }
            catch (Exception e) { return "cannot read it as a zip file (" + e.Message + ")"; }
            return null;
        }

        public static string CheckChd(string path)
        {
            if (string.IsNullOrEmpty(path)) return "not chosen";
            if (!File.Exists(path)) return "file not found";
            try
            {
                byte[] h = new byte[8];
                using (FileStream f = File.OpenRead(path)) { if (f.Read(h, 0, 8) != 8) return "too small"; }
                if (Encoding.ASCII.GetString(h) != "MComprHD") return "not a CHD image";
            }
            catch (Exception e) { return e.Message; }
            return null;
        }

        static string First(params string[] paths) { foreach (string p in paths) if (File.Exists(p)) return p; return null; }

        // [kinst.zip, kinst2.zip, kinst.chd, kinst2.chd] found in a folder, in MAME's usual layouts
        public static string[] FromFolder(string dir)
        {
            string[] r = new string[4];
            if (string.IsNullOrEmpty(dir) || !Directory.Exists(dir)) return r;
            Func<string, string> J = s => Path.Combine(dir, s);
            r[0] = First(J(@"roms\kinst.zip"), J("kinst.zip"));
            r[1] = First(J(@"roms\kinst2.zip"), J("kinst2.zip"));
            r[2] = First(J(@"roms\kinst\kinst.chd"), J(@"chds\kinst\kinst.chd"), J(@"chds\kinst.chd"), J(@"kinst\kinst.chd"), J("kinst.chd"));
            r[3] = First(J(@"roms\kinst2\kinst2.chd"), J(@"chds\kinst2\kinst2.chd"), J(@"chds\kinst2.chd"), J(@"kinst2\kinst2.chd"), J("kinst2.chd"));
            return r;
        }

        public static string[] Guesses()
        {
            string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            List<string> g = new List<string> { @"C:\MAME", @"D:\MAME", @"E:\MAME", Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "MAME"),
                Path.Combine(home, "MAME"), Path.Combine(home, @"Downloads\MAME"), Path.Combine(home, @"Desktop\MAME"), Path.Combine(home, @"Documents\MAME"),
                Path.Combine(home, "Downloads"), Path.Combine(home, "Desktop"), Path.Combine(home, "Documents") };
            string here = Path.GetDirectoryName(Application.ExecutablePath);
            g.Add(here); g.Add(Path.Combine(here, "MAME"));
            return g.ToArray();
        }

        // the paths KI Ultimate's own setup last used (its install-log.txt), if they are still there
        public static string[] FromInstallLog(string installDir)
        {
            string[] r = new string[4];
            try
            {
                string log = Path.Combine(installDir, "install-log.txt");
                if (!File.Exists(log)) return r;
                string line = File.ReadAllLines(log).LastOrDefault(l => l.StartsWith("MAME files: "));
                if (line == null) return r;
                string[] keys = { "kinst.zip", "kinst2.zip", "kinst.chd", "kinst2.chd" };
                foreach (string part in line.Substring(12).Split(new[] { " | " }, StringSplitOptions.None))
                {
                    int eq = part.IndexOf('='); if (eq < 0) continue;
                    int k = Array.IndexOf(keys, part.Substring(0, eq)); string p = part.Substring(eq + 1);
                    if (k >= 0 && p != "-" && File.Exists(p)) r[k] = p;
                }
            }
            catch { }
            return r;
        }

        // what KI Ultimate's setup already took from the MAME files in a folder (then they are not needed again)
        public static bool RomsDone(string dir)
        {
            string a = Path.Combine(dir, "ki-arcade", "roms");
            return KinstFiles.All(f => Size(Path.Combine(a, "kinst", f)) == 524288) && Kinst2Files.All(f => Size(Path.Combine(a, "kinst2", f)) == 524288);
        }
        public static bool DiskDone(string dir)
        {
            string d = Path.Combine(dir, "ki-arcade", "disk");
            return Size(Path.Combine(d, "kinst.raw")) > (100L << 20) && Size(Path.Combine(d, "kinst2.raw")) > (100L << 20);
        }
        static long Size(string p) { try { return File.Exists(p) ? new FileInfo(p).Length : -1; } catch { return -1; } }
    }

    // ------------------------------------------------------------------------------------------------ the work
    enum Dest { Sd, Folder, Zip }

    class Plan
    {
        public bool UseInstall;                 // a KI Ultimate install of the right version, used as it is
        public string Install;                  // its folder (holds ki-ultimate and ki-arcade)
        public string[] Mame = new string[4];   // kinst.zip, kinst2.zip, kinst.chd, kinst2.chd (null: already taken)
        public string Work;                     // KI Ultimate NX Setup's own folder: KI Ultimate, the downloads, the log
        public Dest Dest; public string Target; // the SD card's root, a folder, or a zip file
        public bool Packs = true;
    }

    class Engine
    {
        public volatile string Status = "Starting", Detail = "";
        public volatile int Progress;           // 0..1000
        long statusSince = DateTime.Now.Ticks;
        public DateTime StatusSince { get { return new DateTime(Interlocked.Read(ref statusSince)); } }
        // the phase shown in bold: its own timer restarts when it changes (KI Ultimate's longest step shows nothing new for 10+ minutes)
        void SetStatus(string s) { if (s != Status) { Status = s; Interlocked.Exchange(ref statusSince, DateTime.Now.Ticks); } }
        // a tool line from KI Ultimate's build, short: "[native-stages]   $ ...\tools\build-native-ship-stage.js ..." -> "native-stages: running build-native-ship-stage.js"
        static string Clean(string l)
        {
            Match m = Regex.Match(l, @"^\[([^\]]+)\]\s*\$\s.*?[\\/]tools[\\/](?:[^\s""]*[\\/])?([^\s""\\/]+\.(?:js|mjs|py))");
            if (m.Success) return m.Groups[1].Value + ": running " + m.Groups[2].Value;
            l = l.Trim(); return l.Length > 150 ? l.Substring(0, 150) + "..." : l;
        }
        public readonly ConcurrentQueue<string> Lines = new ConcurrentQueue<string>();
        public volatile bool Finished, Ok, Cancelled;
        public string Error, Summary;
        volatile Process current;
        readonly Plan p; readonly Info info;
        readonly object gate = new object();
        string logFile, nodeFromUpstream;

        public Engine(Plan p, Info info) { this.p = p; this.info = info; }
        public string LogFile { get { return logFile; } }

        void Log(string s)
        {
            Lines.Enqueue(s);
            lock (gate) { try { if (logFile != null) File.AppendAllText(logFile, DateTime.Now.ToString("HH:mm:ss ") + s + "\r\n"); } catch { } }
        }
        void Set(double from, double to, double f) { Progress = (int)(1000 * (from + (to - from) * Math.Max(0, Math.Min(1, f)))); }
        void Check() { if (Cancelled) throw new OperationCanceledException(); }

        public void Cancel()
        {
            Cancelled = true;
            Process pr = current;
            if (pr != null) { try { Process.Start(new ProcessStartInfo("taskkill", "/T /F /PID " + pr.Id) { CreateNoWindow = true, UseShellExecute = false }).WaitForExit(10000); } catch { } }
        }

        public void Run()
        {
            try
            {
                Directory.CreateDirectory(p.Work);
                logFile = Path.Combine(p.Work, "nx-setup-log.txt");
                Log("KI Ultimate NX Setup " + Program.Version + ": KI Ultimate NX " + info.PortVersion + " for KI Ultimate " + info.GameVersion + " (" + Net.Base + ")");
                string src; double packFrom;
                if (p.UseInstall) { src = p.Install; packFrom = 0.10; Log("Using KI Ultimate at " + src); }
                else { RunUpstream(); src = p.Work; packFrom = 0.78; }
                Check();
                SetStatus("Downloading KI Ultimate NX " + info.PortVersion); Detail = "";
                string nx = Path.Combine(p.Work, "nx");
                DownloadFiles(nx, p.UseInstall ? 0.0 : 0.72, packFrom - 0.01);
                Check();
                string node = FindNode(src);
                string icon = MakeIcon(src, nx);
                Pack(node, nx, src, icon, packFrom, 1.0);
                Progress = 1000; SetStatus("Done"); Detail = ""; Ok = true;
            }
            catch (OperationCanceledException) { Error = "Stopped. Run setup again to continue where it stopped."; }
            catch (Exception e) { Error = e.Message; }
            finally { if (Error != null) Log("!! " + Error); else Log("Done."); Finished = true; }
        }

        // ---- 1. KI Ultimate's own setup, silently, into the work folder
        void RunUpstream()
        {
            string tools = Path.Combine(p.Work, "tools"); Directory.CreateDirectory(tools);
            string chdman = Path.Combine(tools, "chdman.exe");
            Program.Extract("chdman.exe", chdman); Program.Extract("chdman-COPYING.txt", Path.Combine(tools, "chdman-COPYING.txt")); Program.Extract("chdman-README.txt", Path.Combine(tools, "chdman-README.txt"));
            string exe = Path.Combine(p.Work, "downloads", "KI.Ultimate.Setup-" + info.GameVersion + ".exe");
            if (!Net.Have(exe, info.UpstreamSize, info.UpstreamSha256))
            {
                SetStatus("Downloading KI Ultimate " + info.GameVersion + " (" + (info.UpstreamSize >> 20) + " MB)");
                Log("Downloading " + info.UpstreamUrl);
                long got = 0;
                Net.Download(info.UpstreamUrl, exe, info.UpstreamSize, info.UpstreamSha256, n => { got += n; Set(0.0, 0.06, (double)got / Math.Max(1, info.UpstreamSize)); }, () => Cancelled);
            }
            Log("KI Ultimate " + info.GameVersion + " setup: " + exe + " (SHA-256 checked)");
            Set(0, 1, 0.06);
            string args = "/silent " + Q("/dir=" + p.Work) + " " + Q("/chdman=" + chdman) + " /noshortcuts";
            string[] keys = { "kinstzip", "kinst2zip", "kinstchd", "kinst2chd" };
            for (int i = 0; i < 4; i++) if (p.Mame[i] != null) args += " " + Q("/" + keys[i] + "=" + p.Mame[i]);
            SetStatus("KI Ultimate's setup: starting"); Detail = "";
            Log("Running KI Ultimate's setup (it builds the game's data from your MAME files: 30 to 90 minutes the first time)");
            string logPath = Path.Combine(p.Work, "install-log.txt");
            long at = File.Exists(logPath) ? new FileInfo(logPath).Length : 0;
            string pending = "", failure = null;
            Action poll = () =>
            {
                if (!File.Exists(logPath)) return;
                try
                {
                    using (FileStream f = new FileStream(logPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                    {
                        if (f.Length < at) at = 0;
                        if (f.Length == at) return;
                        f.Seek(at, SeekOrigin.Begin);
                        byte[] b = new byte[f.Length - at]; int n = 0;
                        while (n < b.Length) { int k = f.Read(b, n, b.Length - n); if (k <= 0) break; n += k; }
                        at += n;
                        string text = pending + Encoding.UTF8.GetString(b, 0, n);
                        string[] lines = text.Split('\n');
                        pending = lines[lines.Length - 1];
                        for (int i = 0; i < lines.Length - 1; i++)
                        {
                            string l = lines[i].TrimEnd('\r');
                            Match m = Regex.Match(l, @"^\.\. progress: (\d+)/(\d+) done");
                            if (m.Success) { Set(0.06, 0.70, (double)int.Parse(m.Groups[1].Value) / Math.Max(1, int.Parse(m.Groups[2].Value))); continue; }
                            if (l.StartsWith("== ")) { SetStatus("KI Ultimate's setup: " + l.Substring(3)); Log(l.Substring(3)); }
                            else if (l.StartsWith("[") && l.Trim().Length > 0) Detail = Clean(l);
                            else if (l.StartsWith("Node.js: ")) { Log(l); int cut = l.LastIndexOf(" ("); nodeFromUpstream = (cut > 9 ? l.Substring(9, cut - 9) : l.Substring(9)).Trim(); }
                            else if (l.StartsWith("INSTALL FAILED: ")) { failure = l.Substring(16); Log(l); }
                            else if (l.StartsWith("!! ")) { if (failure == null) failure = l.Substring(3); Log(l); }
                            else if (l.StartsWith("INSTALL OK") || l.StartsWith("Python: ") || l.StartsWith("MAME files: ") || l.StartsWith("Building the game data")) Log(l);
                        }
                    }
                }
                catch (IOException) { }
            };
            ProcessStartInfo si = new ProcessStartInfo(exe, args) { UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = p.Work };
            using (Process pr = Process.Start(si))
            {
                current = pr;
                while (!pr.WaitForExit(500)) poll();
                pr.WaitForExit(); poll(); current = null;
                Check();
                if (pr.ExitCode != 0)
                    throw new Exception("KI Ultimate's setup stopped: " + (failure ?? ("exit code " + pr.ExitCode)) + "\r\nRun setup again to continue where it stopped. KI Ultimate's own log: " + logPath);
            }
            Set(0, 1, 0.70);
        }

        // ---- 2. the port's files and the packager, from the installer's repository
        void DownloadFiles(string nx, double from, double to)
        {
            long total = Math.Max(1, info.Files.Sum(f => f.Size)), done = 0;
            int fetched = 0;
            foreach (FileEntry f in info.Files)
            {
                Check();
                string dest = Path.Combine(nx, Path.Combine(f.Path.Split('/')));
                if (Net.Have(dest, f.Size, f.Sha256)) { done += f.Size; Set(from, to, (double)done / total); continue; }
                Net.Download(Net.Url(f.Path), dest, f.Size, f.Sha256, n => { done += n; Set(from, to, (double)done / total); }, () => Cancelled);
                fetched++;
            }
            File.WriteAllText(Path.Combine(nx, "package.json"), "{ \"private\": true, \"type\": \"module\" }\n");
            Log("KI Ultimate NX " + info.PortVersion + ": " + info.Files.Count + " files checked, " + fetched + " downloaded");
        }

        // ---- Node.js: the one KI Ultimate's setup used, one already on the PC, or a private copy
        static bool NodeOk(string exe)
        {
            if (string.IsNullOrEmpty(exe) || !File.Exists(exe)) return false;
            try
            {
                ProcessStartInfo si = new ProcessStartInfo(exe, "--version") { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true };
                using (Process pr = Process.Start(si))
                {
                    string o = pr.StandardOutput.ReadToEnd();
                    if (!pr.WaitForExit(20000)) { try { pr.Kill(); } catch { } return false; }
                    Match m = Regex.Match(o, @"v(\d+)\.");
                    return pr.ExitCode == 0 && m.Success && int.Parse(m.Groups[1].Value) >= 18;
                }
            }
            catch { return false; }
        }

        static string OnPath(string exe)
        {
            foreach (string d in (Environment.GetEnvironmentVariable("PATH") ?? "").Split(';'))
            {
                if (d.Trim().Length == 0) continue;
                try { string c = Path.Combine(d.Trim().Trim('"'), exe); if (File.Exists(c)) return c; } catch { }
            }
            return null;
        }

        string FindNode(string src)
        {
            string[] cands = { nodeFromUpstream, Path.Combine(src, "runtime", "node", "node.exe"), Path.Combine(p.Work, "runtime", "node", "node.exe"),
                OnPath("node.exe"), Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "nodejs", "node.exe") };
            foreach (string c in cands) if (NodeOk(c)) { Log("Node.js: " + c); return c; }
            return GetNode();
        }

        string GetNode()
        {
            SetStatus("Downloading Node.js (about 30 MB)");
            JavaScriptSerializer js = new JavaScriptSerializer { MaxJsonLength = int.MaxValue };
            object[] list = (object[])js.DeserializeObject(Encoding.UTF8.GetString(Net.Bytes("https://nodejs.org/dist/index.json")));
            string version = null;
            foreach (object o in list)
            {
                Dictionary<string, object> r = (Dictionary<string, object>)o;
                if (r["lts"] is bool) continue;
                if (!((object[])r["files"]).Contains("win-x64-zip")) continue;
                version = (string)r["version"]; break;
            }
            if (version == null) throw new Exception("Could not find a Node.js download on nodejs.org.");
            string dir = Path.Combine(p.Work, "runtime", "node"), zip = Path.Combine(p.Work, "runtime", "node.zip"), name = "node-" + version + "-win-x64";
            Directory.CreateDirectory(dir);
            Log("Downloading Node.js " + version);
            using (WebClient w = new WebClient()) { w.Headers[HttpRequestHeader.UserAgent] = "KI-Ultimate-NX-Setup"; w.DownloadFile("https://nodejs.org/dist/" + version + "/" + name + ".zip", zip); }
            using (ZipArchive z = ZipFile.OpenRead(zip))
                foreach (string f in new[] { "node.exe", "LICENSE" })
                {
                    ZipArchiveEntry e = z.GetEntry(name + "/" + f);
                    if (e != null) e.ExtractToFile(Path.Combine(dir, f), true);
                }
            File.Delete(zip);
            string exe = Path.Combine(dir, "node.exe");
            if (!NodeOk(exe)) throw new Exception("The downloaded Node.js does not run.");
            return exe;
        }

        // ---- the homebrew menu icon from the player's own title logo, as the installer page draws it (lib/icon.js)
        string MakeIcon(string src, string nx)
        {
            try
            {
                string png = Path.Combine(src, "ki-ultimate", "img", "Ultimate.png"), jpg = Path.Combine(nx, "icon.jpg");
                using (Bitmap logo = new Bitmap(png))
                using (Bitmap c = new Bitmap(256, 256, PixelFormat.Format24bppRgb))
                using (Graphics g = Graphics.FromImage(c))
                {
                    g.SmoothingMode = SmoothingMode.AntiAlias; g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                    g.CompositingQuality = CompositingQuality.HighQuality; g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                    using (LinearGradientBrush bg = new LinearGradientBrush(new Rectangle(0, -1, 256, 258), Color.Black, Color.Black, LinearGradientMode.Vertical))
                    {
                        ColorBlend cb = new ColorBlend();
                        cb.Positions = new float[] { 0f, 0.42f, 0.6f, 0.78f, 0.92f, 1f };
                        cb.Colors = new[] { Hex("120e24"), Hex("1f1430"), Hex("5a1a12"), Hex("b4440f"), Hex("e07a1c"), Hex("f0a030") };
                        bg.InterpolationColors = cb;
                        g.FillRectangle(bg, 0, 0, 256, 256);
                    }
                    int w = 248, h = (int)Math.Round(w * (double)logo.Height / logo.Width), x = (256 - w) / 2, y = (int)Math.Round(118 - h / 2.0);
                    // the shadow: the logo's shape in black, spread a few pixels (the page uses a 10 px canvas blur)
                    using (ImageAttributes ia = new ImageAttributes())
                    {
                        ColorMatrix cm = new ColorMatrix(new float[][] { new float[] { 0, 0, 0, 0, 0 }, new float[] { 0, 0, 0, 0, 0 }, new float[] { 0, 0, 0, 0, 0 }, new float[] { 0, 0, 0, 0.1f, 0 }, new float[] { 0, 0, 0, 0, 1 } });
                        ia.SetColorMatrix(cm);
                        for (int dx = -4; dx <= 4; dx += 2) for (int dy = -4; dy <= 4; dy += 2)
                            g.DrawImage(logo, new Rectangle(x + dx, y + dy, w, h), 0, 0, logo.Width, logo.Height, GraphicsUnit.Pixel, ia);
                    }
                    g.DrawImage(logo, new Rectangle(x, y, w, h));
                    ImageCodecInfo jpeg = ImageCodecInfo.GetImageEncoders().First(e => e.FormatID == ImageFormat.Jpeg.Guid);
                    using (EncoderParameters ep = new EncoderParameters(1))
                    {
                        ep.Param[0] = new EncoderParameter(System.Drawing.Imaging.Encoder.Quality, 92L);
                        c.Save(jpg, jpeg, ep);
                    }
                }
                return jpg;
            }
            catch (Exception e) { Log("(no icon: " + e.Message + ")"); return null; }
        }
        static Color Hex(string h) { return Color.FromArgb(Convert.ToInt32(h.Substring(0, 2), 16), Convert.ToInt32(h.Substring(2, 2), 16), Convert.ToInt32(h.Substring(4, 2), 16)); }

        // ---- 3. the package, by the installer's own build code (lib/nxpack.mjs)
        void Pack(string node, string nx, string src, string icon, double from, double to)
        {
            string script = Path.Combine(nx, "lib", "nxpack.mjs"), rel = Path.Combine(nx, "release");
            string args = Q(script) + " --src " + Q(src) + " --rel " + Q(rel);
            List<string> problems = new List<string>();
            int code = RunNode(node, args + " --check", l => { if (l.StartsWith("@problem ")) problems.Add(l.Substring(9)); else if (l.Length > 0) Log(l.StartsWith("@log ") ? l.Substring(5) : l); });
            Check();
            if (code == 2) throw new Exception("KI Ultimate at " + src + " cannot be used:\r\n" + string.Join("\r\n", problems));
            if (code != 0) throw new Exception("The packager did not start (exit code " + code + "). The log: " + logFile);
            args += (p.Dest == Dest.Zip ? " --zip " : " --out ") + Q(p.Target);
            if (icon != null) args += " --icon " + Q(icon);
            if (!p.Packs) args += " --no-packs";
            string what = p.Dest == Dest.Sd ? "Writing KI Ultimate NX to your SD card" : "Making KI Ultimate NX";
            SetStatus(what); Detail = "Compiling the arcade programs for the Switch (2 to 5 minutes)";
            string err = null, done = null;
            code = RunNode(node, args, l =>
            {
                if (l.StartsWith("@progress "))
                {
                    string[] a = l.Split(new[] { ' ' }, 4); double d, t;
                    if (a.Length >= 3 && double.TryParse(a[1], NumberStyles.Float, CultureInfo.InvariantCulture, out d) && double.TryParse(a[2], NumberStyles.Float, CultureInfo.InvariantCulture, out t) && t > 0)
                    { Set(from, to, d / t); if (a.Length > 3) Detail = a[3]; }
                }
                else if (l.StartsWith("@log ")) { Log(l.Substring(5)); Detail = l.Substring(5); }
                else if (l.StartsWith("@error ")) { err = l.Substring(7); Log("!! " + err); }
                else if (l.StartsWith("@done ")) done = l;
                else if (l.Length > 0) Log(l);
            });
            Check();
            if (code != 0 || done == null) throw new Exception("Making the Switch files stopped: " + (err ?? ("exit code " + code)) + "\r\nRun setup again to continue. The log: " + logFile);
            string[] r = done.Split(' ');
            long bytes = long.Parse(r[2], CultureInfo.InvariantCulture), written = long.Parse(r[3], CultureInfo.InvariantCulture);
            Summary = r[1] + " files, " + (bytes / 1e9).ToString("0.0", CultureInfo.InvariantCulture) + " GB" + (written < bytes ? " (" + (written / 1e9).ToString("0.0", CultureInfo.InvariantCulture) + " GB of it new or changed)" : "");
            Log("KI Ultimate NX is ready: " + Summary + " -> " + p.Target);
        }

        int RunNode(string node, string args, Action<string> onLine)
        {
            ProcessStartInfo si = new ProcessStartInfo(node, args)
            {
                UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8, WorkingDirectory = p.Work
            };
            object lineGate = new object();
            using (Process pr = new Process { StartInfo = si })
            {
                DataReceivedEventHandler h = (s, e) => { if (e.Data != null) lock (lineGate) onLine(e.Data); };
                pr.OutputDataReceived += h; pr.ErrorDataReceived += h;
                pr.Start(); current = pr;
                pr.BeginOutputReadLine(); pr.BeginErrorReadLine();
                pr.WaitForExit(); current = null;
                return pr.ExitCode;
            }
        }

        // a command-line argument, quoted as Windows programs read it
        public static string Q(string s)
        {
            if (s.Length > 0 && s.IndexOfAny(new[] { ' ', '\t', '"' }) < 0) return s;
            StringBuilder b = new StringBuilder("\""); int slashes = 0;
            foreach (char c in s)
            {
                if (c == '\\') { slashes++; continue; }
                if (c == '"') { b.Append('\\', slashes * 2 + 1); b.Append('"'); }
                else { b.Append('\\', slashes); b.Append(c); }
                slashes = 0;
            }
            b.Append('\\', slashes * 2); b.Append('"'); return b.ToString();
        }
    }

    // ------------------------------------------------------------------------------------------------ the window
    class Wizard : Form
    {
        readonly bool checkSig;
        Info info;
        Engine engine; Thread worker; DateTime started; Plan plan;
        readonly List<Panel> pages = new List<Panel>(); int page;
        Button back, next, cancel;
        static readonly Color Accent = Color.FromArgb(224, 160, 48), Dark = Color.FromArgb(26, 20, 40);

        // welcome
        Label welcomeStatus; Button retry;
        // source
        RadioButton rbBuild, rbUse; TextBox[] mameBox = new TextBox[4]; Label[] mameOk = new Label[4]; Label mameNote, buildNote, useLabel; TextBox installBox; Label installStatus;
        // destination
        RadioButton rbSd, rbFolder, rbZip; ComboBox drives; TextBox folderBox, zipBox; CheckBox packs; Label workLabel, destNote; Button workChange; string work;
        // run
        Label runStatus, runTime, runDetail; ProgressBar bar; TextBox logBox; System.Windows.Forms.Timer timer;
        // done
        Label doneTitle, doneText; Button openFolder, openLog;

        static readonly string[] MameNames = { "kinst.zip", "kinst2.zip", "kinst.chd", "kinst2.chd" };

        public Wizard(string work, bool checkSig)
        {
            this.checkSig = checkSig; this.work = work;
            Text = "KI Ultimate NX Setup"; ClientSize = new Size(760, 540); FormBorderStyle = FormBorderStyle.FixedDialog; MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen; Font = new Font("Segoe UI", 9f);
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }   // the title bar: the program's own icon (icon.ico)
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }

            Panel head = new Panel { BackColor = Dark }; head.SetBounds(0, 0, 760, 66); Controls.Add(head);
            head.Controls.Add(new Label { Text = "KI Ultimate NX Setup", ForeColor = Color.White, Font = new Font("Segoe UI", 15f, FontStyle.Bold), AutoSize = true, Location = new Point(20, 8) });
            head.Controls.Add(new Label { Text = "KI Ultimate for your Nintendo Switch, made from your own MAME files", ForeColor = Color.FromArgb(200, 190, 215), AutoSize = true, Location = new Point(23, 40) });
            Panel strip = new Panel { BackColor = Accent }; strip.SetBounds(0, 66, 760, 3); Controls.Add(strip);

            back = new Button { Text = "< Back" }; back.SetBounds(452, 500, 90, 28); back.Click += (s, e) => Go(page - 1); Controls.Add(back);
            next = new Button { Text = "Next >" }; next.SetBounds(548, 500, 100, 28); next.Click += (s, e) => Next(); Controls.Add(next);
            cancel = new Button { Text = "Cancel" }; cancel.SetBounds(656, 500, 90, 28); cancel.Click += (s, e) => { if (page == 3) StopRun(); else Close(); }; Controls.Add(cancel);
            Controls.Add(new Label { BorderStyle = BorderStyle.Fixed3D, Bounds = new Rectangle(0, 488, 760, 2) });
            AcceptButton = next;

            BuildWelcome(); BuildSource(); BuildDest(); BuildRun(); BuildDone();
            Go(0);
            Shown += (s, e) => LoadInfo();
            FormClosing += OnClosing;
        }

        Panel NewPage(string title)
        {
            Panel p = new Panel { Visible = false }; p.SetBounds(0, 70, 760, 416); Controls.Add(p); pages.Add(p);
            p.Controls.Add(new Label { Text = title, Font = new Font("Segoe UI", 12f, FontStyle.Bold), AutoSize = true, Location = new Point(22, 14) });
            return p;
        }
        static Label Text_(Panel p, string text, int x, int y, int w, int h) { Label l = new Label { Text = text, Bounds = new Rectangle(x, y, w, h) }; p.Controls.Add(l); return l; }
        static LinkLabel Kofi(Panel p, int y)
        {
            LinkLabel k = new LinkLabel { Text = "Support the port on Ko-fi: ko-fi.com/thorhax", AutoSize = true, Location = new Point(24, y) };
            k.LinkArea = new LinkArea(27, 17); k.LinkClicked += (s, e) => { try { Process.Start("https://ko-fi.com/thorhax"); } catch { } };
            p.Controls.Add(k); return k;
        }

        void BuildWelcome()
        {
            Panel p = NewPage("Make KI Ultimate NX for your Switch");
            Text_(p, "This program makes KI Ultimate NX, the Nintendo Switch port of KI Ultimate, from your own MAME files and puts it on your SD card.\r\n\r\n" +
                "You need:\r\n" +
                "   \u2022  kinst.zip and kinst.chd (Killer Instinct v1.5d), kinst2.zip and kinst2.chd (Killer Instinct 2 v1.4) from MAME\r\n" +
                "   \u2022  a Switch with the homebrew menu, and its SD card in this PC (or make the files in a folder and copy them later)\r\n" +
                "   \u2022  about 10 GB free on this PC and 5 GB on the SD card, and an internet connection\r\n\r\n" +
                "Setup downloads KI Ultimate and runs its own setup, which builds the game's data from your MAME files. Then it makes the Switch files " +
                "and writes them to the card. The first time takes about 45 to 120 minutes; you can leave it running. chdman is included.\r\n\r\n" +
                "Nothing from the games is downloaded: everything is made on this PC from your files, for your own use. Please do not share what it makes.",
                24, 50, 712, 230);
            welcomeStatus = Text_(p, "Checking for KI Ultimate NX's files...", 24, 300, 600, 40);
            retry = new Button { Text = "Try again", Visible = false }; retry.SetBounds(628, 296, 100, 28); retry.Click += (s, e) => LoadInfo(); p.Controls.Add(retry);
            Kofi(p, 384);
        }

        void BuildSource()
        {
            Panel p = NewPage("Your game files");
            rbBuild = new RadioButton { Text = "Make it from my MAME files", AutoSize = true, Location = new Point(24, 48), Checked = true }; p.Controls.Add(rbBuild);
            for (int i = 0; i < 4; i++)
            {
                int y = 78 + i * 32, k = i;
                Text_(p, MameNames[i], 48, y + 3, 80, 20);
                mameBox[i] = new TextBox(); mameBox[i].SetBounds(130, y, 430, 23); mameBox[i].TextChanged += (s, e) => CheckSource(); p.Controls.Add(mameBox[i]);
                Button b = new Button { Text = "Browse..." }; b.SetBounds(566, y - 1, 80, 25); b.Click += (s, e) => BrowseMame(k); p.Controls.Add(b);
                mameOk[i] = Text_(p, "", 652, y + 3, 100, 20);
            }
            Button find = new Button { Text = "Find them in a folder..." }; find.SetBounds(130, 206, 170, 26); find.Click += (s, e) => FindMame(); p.Controls.Add(find);
            mameNote = Text_(p, "", 310, 210, 440, 36); mameNote.ForeColor = Color.Firebrick;
            buildNote = Text_(p, "", 48, 248, 700, 34); buildNote.ForeColor = Color.DimGray;
            rbUse = new RadioButton { Text = "Use my KI Ultimate install", AutoSize = true, Location = new Point(24, 292) }; p.Controls.Add(rbUse);
            useLabel = Text_(p, "", 48, 316, 700, 18); useLabel.ForeColor = Color.DimGray;
            installBox = new TextBox(); installBox.SetBounds(48, 338, 512, 23); installBox.TextChanged += (s, e) => { if (installBox.Focused) rbUse.Checked = true; CheckSource(); }; p.Controls.Add(installBox);
            Button bi = new Button { Text = "Browse..." }; bi.SetBounds(566, 337, 80, 25); bi.Click += (s, e) => BrowseInstall(); p.Controls.Add(bi);
            installStatus = Text_(p, "", 48, 366, 700, 40);
            rbBuild.CheckedChanged += (s, e) => CheckSource(); rbUse.CheckedChanged += (s, e) => CheckSource();
        }

        void BuildDest()
        {
            Panel p = NewPage("Where should KI Ultimate NX go?");
            rbSd = new RadioButton { Text = "My Switch's SD card", AutoSize = true, Location = new Point(24, 48), Checked = true }; p.Controls.Add(rbSd);
            drives = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList }; drives.SetBounds(48, 74, 420, 24); drives.SelectedIndexChanged += (s, e) => rbSd.Checked = true; p.Controls.Add(drives);
            Button refresh = new Button { Text = "Look again" }; refresh.SetBounds(474, 73, 90, 25); refresh.Click += (s, e) => FillDrives(); p.Controls.Add(refresh);
            rbFolder = new RadioButton { Text = "A folder on this PC (then copy its switch folder to the root of the SD card)", AutoSize = true, Location = new Point(24, 112) }; p.Controls.Add(rbFolder);
            folderBox = new TextBox(); folderBox.SetBounds(48, 138, 512, 23); folderBox.TextChanged += (s, e) => { if (folderBox.Focused) rbFolder.Checked = true; }; p.Controls.Add(folderBox);
            Button bf = new Button { Text = "Browse..." }; bf.SetBounds(566, 137, 80, 25); bf.Click += (s, e) => BrowseFolder(); p.Controls.Add(bf);
            rbZip = new RadioButton { Text = "A zip file (then unzip it to the root of the SD card)", AutoSize = true, Location = new Point(24, 176) }; p.Controls.Add(rbZip);
            zipBox = new TextBox(); zipBox.SetBounds(48, 202, 512, 23); zipBox.TextChanged += (s, e) => { if (zipBox.Focused) rbZip.Checked = true; }; p.Controls.Add(zipBox);
            Button bz = new Button { Text = "Browse..." }; bz.SetBounds(566, 201, 80, 25); bz.Click += (s, e) => BrowseZip(); p.Controls.Add(bz);
            packs = new CheckBox { Text = "Include the custom characters and stages that come with KI Ultimate", AutoSize = true, Checked = true, Location = new Point(24, 244) }; p.Controls.Add(packs);
            workLabel = Text_(p, "", 24, 278, 610, 36);
            workChange = new Button { Text = "Change..." }; workChange.SetBounds(640, 280, 90, 25); workChange.Click += (s, e) => BrowseWork(); p.Controls.Add(workChange);
            destNote = Text_(p, "KI Ultimate NX goes into switch\\ki-ultimate on the card. Your saves and settings there are kept, and files that have not changed are not written again.", 24, 326, 712, 40);
            destNote.ForeColor = Color.DimGray;
            folderBox.Text = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Desktop), "KI Ultimate NX for SD card");
            zipBox.Text = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Desktop), "KI Ultimate NX.zip");
        }

        void BuildRun()
        {
            Panel p = NewPage("Making KI Ultimate NX");
            runStatus = Text_(p, "", 24, 50, 712, 36); runStatus.Font = new Font("Segoe UI", 9.5f, FontStyle.Bold);
            bar = new ProgressBar { Maximum = 1000 }; bar.SetBounds(24, 88, 712, 22); p.Controls.Add(bar);
            runTime = Text_(p, "", 24, 114, 712, 18); runTime.ForeColor = Color.DimGray;
            runDetail = Text_(p, "", 24, 134, 712, 18); runDetail.ForeColor = Color.DimGray; runDetail.AutoEllipsis = true;
            logBox = new TextBox { Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical, Font = new Font("Consolas", 8.25f), BackColor = Color.White, WordWrap = false };
            logBox.SetBounds(24, 158, 712, 246); p.Controls.Add(logBox);
            timer = new System.Windows.Forms.Timer { Interval = 250 }; timer.Tick += (s, e) => Tick();
        }

        void BuildDone()
        {
            Panel p = NewPage("");
            doneTitle = (Label)p.Controls[0];
            doneText = Text_(p, "", 24, 50, 712, 250);
            openFolder = new Button { Text = "Open the folder" }; openFolder.SetBounds(24, 318, 140, 28); p.Controls.Add(openFolder);
            openFolder.Click += (s, e) => { try { Process.Start("explorer.exe", "\"" + (plan.Dest == Dest.Zip ? Path.GetDirectoryName(plan.Target) : plan.Target) + "\""); } catch { } };
            openLog = new Button { Text = "Open the log" }; openLog.SetBounds(172, 318, 120, 28); p.Controls.Add(openLog);
            openLog.Click += (s, e) => { try { Process.Start("notepad.exe", "\"" + engine.LogFile + "\""); } catch { } };
            Kofi(p, 384);
        }

        // ---- pages
        void Go(int i)
        {
            if (i < 0 || i >= pages.Count) return;
            page = i;
            for (int k = 0; k < pages.Count; k++) pages[k].Visible = k == i;
            back.Enabled = i == 1 || i == 2;
            next.Text = i == 2 ? "Make it" : i == 4 ? "Close" : "Next >";
            next.Enabled = i == 0 ? info != null : i != 3;
            cancel.Visible = i != 4; cancel.Enabled = true; cancel.Text = i == 3 ? "Stop" : "Cancel";
            if (i == 1) CheckSource();
            if (i == 2) { FillDrives(); UpdateWork(); }
        }

        void Next()
        {
            if (page == 0) Go(1);
            else if (page == 1) { if (CheckSource()) Go(2); }
            else if (page == 2) Start();
            else if (page == 4) Close();
        }

        void LoadInfo()
        {
            welcomeStatus.Text = "Checking for KI Ultimate NX's files..."; welcomeStatus.ForeColor = SystemColors.ControlText; retry.Visible = false; next.Enabled = false;
            Thread t = new Thread(() =>
            {
                Info got = null; string err = null;
                try { got = Net.LoadInfo(checkSig); } catch (Exception e) { err = e.Message; }
                try { BeginInvoke((Action)(() => Loaded(got, err))); } catch { }
            }) { IsBackground = true };
            t.Start();
        }

        void Loaded(Info got, string err)
        {
            if (got == null)
            {
                welcomeStatus.Text = "Could not get KI Ultimate NX's files: " + err + "\r\nCheck the internet connection, then try again.";
                welcomeStatus.ForeColor = Color.Firebrick; retry.Visible = true; return;
            }
            info = got;
            welcomeStatus.Text = "Ready: KI Ultimate NX " + info.PortVersion + ", for KI Ultimate " + info.GameVersion + "." + (Net.Base.Contains("raw.githubusercontent.com/Thorhax/") ? "" : "\r\n(test files from " + Net.Base + ")");
            welcomeStatus.ForeColor = Color.DarkGreen;
            rbUse.Text = "Use my KI Ultimate " + info.GameVersion + " install (quicker: its data is already built)";
            buildNote.Text = "KI Ultimate " + info.GameVersion + " is downloaded from its GitHub page and set up in setup's own folder. Your files are only read.";
            useLabel.Text = "The folder that holds ki-ultimate and ki-arcade, made by KI Ultimate's own setup (version " + info.GameVersion + " only).";
            FillMame(Mame.FromInstallLog(work));
            string home = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "KI Ultimate");
            FillMame(Mame.FromInstallLog(home));
            foreach (string g in Mame.Guesses()) FillMame(Mame.FromFolder(g));
            if (InstallProblem(home) == null) { installBox.Text = home; rbUse.Checked = true; }
            next.Enabled = page == 0;
            if (page == 1) CheckSource();
        }

        void FillMame(string[] v) { for (int i = 0; i < 4; i++) if (v[i] != null && mameBox[i].Text.Trim().Length == 0) mameBox[i].Text = v[i]; }
        string Box(int i) { string s = mameBox[i].Text.Trim().Trim('"'); return s.Length == 0 ? null : s; }

        // null if the folder is a usable KI Ultimate install of the right version
        string InstallProblem(string dir)
        {
            if (string.IsNullOrEmpty(dir)) return "Choose the folder.";
            if (info == null) return "...";
            if (!Directory.Exists(Path.Combine(dir, "ki-ultimate")) || !Directory.Exists(Path.Combine(dir, "ki-arcade")))
            {
                if (File.Exists(Path.Combine(dir, "version.json")) && Directory.Exists(Path.Combine(dir, "..", "ki-arcade"))) return "This is the ki-ultimate folder: choose the folder one level up.";
                if (Mame.FromFolder(dir).Any(x => x != null)) return "This looks like your MAME folder: choose it above, under \"Make it from my MAME files\".";
                return "This is not a KI Ultimate install folder: it must hold ki-ultimate and ki-arcade.";
            }
            string v = null;
            try { v = (string)((Dictionary<string, object>)new JavaScriptSerializer().DeserializeObject(File.ReadAllText(Path.Combine(dir, "ki-ultimate", "version.json"))))["version"]; } catch { }
            if (v == null) return "Its ki-ultimate\\version.json cannot be read.";
            if (v != info.GameVersion) return "This is KI Ultimate " + v + "; KI Ultimate NX is made for " + info.GameVersion + ". Choose \"Make it from my MAME files\" instead: setup makes its own copy of " + info.GameVersion + ".";
            if (!File.Exists(Path.Combine(dir, "ki-arcade", "out", "kinst2_l14.bin")) || !File.Exists(Path.Combine(dir, "ki-ultimate", "js", "engine", "gen", "ki2.js")))
                return "Its data is not complete: run KI Ultimate's own setup again first, or choose \"Make it from my MAME files\".";
            return null;
        }

        bool CheckSource()
        {
            if (info == null) return false;
            bool romsDone = Mame.RomsDone(work), diskDone = Mame.DiskDone(work);
            bool okAll = true; string first = null;
            for (int i = 0; i < 4; i++)
            {
                string s = Box(i);
                bool already = s == null && (i < 2 ? romsDone : diskDone);
                string prob = already ? null : i < 2 ? Mame.CheckZip(s, i == 0 ? Mame.KinstFiles : Mame.Kinst2Files, i == 0 ? "Killer Instinct (kinst)" : "Killer Instinct 2 (kinst2)") : Mame.CheckChd(s);
                mameOk[i].Text = already ? "already in" : prob == null ? "\u2713 OK" : s == null ? "needed" : "not right";
                mameOk[i].ForeColor = prob == null ? Color.DarkGreen : Color.Firebrick;
                if (prob != null) { okAll = false; if (first == null && s != null) first = MameNames[i] + ": " + prob; }
            }
            mameNote.Text = first ?? "";
            string ip = installBox.Text.Trim().Length == 0 ? null : InstallProblem(installBox.Text.Trim().Trim('"'));
            installStatus.Text = installBox.Text.Trim().Length == 0 ? "" : ip ?? "\u2713 KI Ultimate " + info.GameVersion + ", ready to use.";
            installStatus.ForeColor = ip == null ? Color.DarkGreen : Color.Firebrick;
            bool ok = rbUse.Checked ? installBox.Text.Trim().Length > 0 && ip == null : okAll;
            if (page == 1) next.Enabled = ok;
            return ok;
        }

        void BrowseMame(int i)
        {
            using (OpenFileDialog d = new OpenFileDialog { Title = "Choose " + MameNames[i], Filter = MameNames[i] + "|" + MameNames[i] + "|" + (i < 2 ? "Zip files|*.zip" : "CHD images|*.chd") + "|All files|*.*" })
            {
                if (Box(i) != null) { try { d.InitialDirectory = Path.GetDirectoryName(Box(i)); } catch { } }
                if (d.ShowDialog(this) == DialogResult.OK) { mameBox[i].Text = d.FileName; rbBuild.Checked = true; FillMame(Mame.FromFolder(Path.GetDirectoryName(d.FileName))); }
            }
        }

        void FindMame()
        {
            using (FolderBrowserDialog d = new FolderBrowserDialog { Description = "Choose the folder with your MAME files (for example C:\\MAME, or the folder with kinst.zip in it)" })
            {
                if (d.ShowDialog(this) != DialogResult.OK) return;
                string[] v = Mame.FromFolder(d.SelectedPath);
                if (v.All(x => x == null)) { MessageBox.Show(this, "kinst.zip, kinst2.zip, kinst.chd and kinst2.chd are not in that folder (or its roms and chds folders).", "KI Ultimate NX Setup"); return; }
                for (int i = 0; i < 4; i++) if (v[i] != null) mameBox[i].Text = v[i];
                rbBuild.Checked = true;
            }
        }

        void BrowseInstall()
        {
            using (FolderBrowserDialog d = new FolderBrowserDialog { Description = "Choose your KI Ultimate folder (it holds ki-ultimate and ki-arcade)" })
                if (d.ShowDialog(this) == DialogResult.OK) { installBox.Text = d.SelectedPath; rbUse.Checked = true; }
        }

        void FillDrives()
        {
            string was = drives.SelectedItem as string; drives.Items.Clear();
            int pick = -1;
            foreach (DriveInfo d in DriveInfo.GetDrives())
            {
                try
                {
                    if (d.DriveType != DriveType.Removable || !d.IsReady) continue;
                    bool sw = Directory.Exists(Path.Combine(d.RootDirectory.FullName, "switch")) || Directory.Exists(Path.Combine(d.RootDirectory.FullName, "atmosphere"));
                    string label = d.RootDirectory.FullName + "   " + (d.VolumeLabel.Length > 0 ? d.VolumeLabel : "(no name)") + "   " + d.DriveFormat + ",  " +
                        (d.AvailableFreeSpace / 1e9).ToString("0.0", CultureInfo.InvariantCulture) + " GB free" + (sw ? "   (Switch card)" : "");
                    drives.Items.Add(label);
                    if (sw && pick < 0) pick = drives.Items.Count - 1;
                }
                catch { }
            }
            if (drives.Items.Count == 0) { drives.Items.Add("(no SD card found: put it in, then press Look again)"); drives.SelectedIndex = 0; if (rbSd.Checked) rbFolder.Checked = true; return; }
            int keep = was == null ? -1 : drives.Items.IndexOf(was);
            drives.SelectedIndex = keep >= 0 ? keep : pick >= 0 ? pick : 0;
        }
        string SelectedDrive() { string s = drives.SelectedItem as string; return s == null || s.StartsWith("(") ? null : s.Substring(0, s.IndexOf(' ')); }

        void BrowseFolder()
        {
            using (FolderBrowserDialog d = new FolderBrowserDialog { Description = "Choose a folder for KI Ultimate NX's files (setup puts a switch folder in it)" })
                if (d.ShowDialog(this) == DialogResult.OK) { folderBox.Text = d.SelectedPath; rbFolder.Checked = true; }
        }
        void BrowseZip()
        {
            using (SaveFileDialog d = new SaveFileDialog { Title = "Save KI Ultimate NX as a zip", Filter = "Zip file|*.zip", FileName = "KI Ultimate NX.zip" })
                if (d.ShowDialog(this) == DialogResult.OK) { zipBox.Text = d.FileName; rbZip.Checked = true; }
        }
        void BrowseWork()
        {
            using (FolderBrowserDialog d = new FolderBrowserDialog { Description = "Choose setup's own folder: KI Ultimate's files go here (about 5 GB), kept for the next update" })
                if (d.ShowDialog(this) == DialogResult.OK) { work = Path.Combine(d.SelectedPath, "KI Ultimate NX"); UpdateWork(); }
        }
        void UpdateWork()
        {
            bool build = rbBuild.Checked;
            workLabel.Text = build ? "Setup's own folder (KI Ultimate's files, about 5 GB, kept for the next update):\r\n" + work : "Setup's own folder (downloads and the log): " + work;
        }

        // a folder or file name as a full path, or null (and a message) if it cannot be one
        string FullPath(string s)
        {
            try
            {
                string f = Path.GetFullPath(s);
                if (f.IndexOf(':', 2) >= 0 || f.IndexOfAny(Path.GetInvalidPathChars()) >= 0) throw new NotSupportedException();
                return f;
            }
            catch { MessageBox.Show(this, "\"" + s + "\" cannot be used as a folder or file name.", "KI Ultimate NX Setup"); return null; }
        }

        static long Free(string path)
        {
            try { return new DriveInfo(Path.GetPathRoot(Path.GetFullPath(path))).AvailableFreeSpace; } catch { return long.MaxValue; }
        }

        void Start()
        {
            Plan pl = new Plan { UseInstall = rbUse.Checked, Install = installBox.Text.Trim().Trim('"'), Work = work, Packs = packs.Checked };
            for (int i = 0; i < 4; i++) pl.Mame[i] = Box(i);
            if (rbSd.Checked)
            {
                string d = SelectedDrive();
                if (d == null) { MessageBox.Show(this, "No SD card was found. Put the card in this PC and press Look again, or choose a folder.", "KI Ultimate NX Setup"); return; }
                pl.Dest = Dest.Sd; pl.Target = d;
            }
            else if (rbFolder.Checked)
            {
                string f = folderBox.Text.Trim().Trim('"');
                if (f.Length == 0) { MessageBox.Show(this, "Choose a folder.", "KI Ultimate NX Setup"); return; }
                pl.Dest = Dest.Folder; pl.Target = FullPath(f); if (pl.Target == null) return;
                // the package brings its own switch\ki-ultimate: a folder already named so means the one above it
                string tt = pl.Target.TrimEnd('\\', '/');
                if (tt.EndsWith(@"\switch\ki-ultimate", StringComparison.OrdinalIgnoreCase)) tt = tt.Substring(0, tt.Length - 19);
                else if (tt.EndsWith(@"\switch", StringComparison.OrdinalIgnoreCase)) tt = tt.Substring(0, tt.Length - 7);
                if (tt.EndsWith(":")) tt += "\\";
                pl.Target = tt;
            }
            else
            {
                string z = zipBox.Text.Trim().Trim('"');
                if (z.Length == 0) { MessageBox.Show(this, "Choose where to save the zip.", "KI Ultimate NX Setup"); return; }
                if (!z.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)) z += ".zip";
                pl.Dest = Dest.Zip; pl.Target = FullPath(z); if (pl.Target == null) return;
            }
            // room: the package (an update rewrites a changed file next to the old one, so the biggest twice)
            bool there = pl.Dest != Dest.Zip && File.Exists(Path.Combine(pl.Target, "switch", "ki-ultimate", "arcade.pak"));
            long need = there ? 3300000000L : 5200000000L, needWork = pl.UseInstall ? 300000000L : (Mame.DiskDone(work) ? 1000000000L : 6000000000L);
            List<string> low = new List<string>();
            if (Free(pl.Target) < need) low.Add((pl.Dest == Dest.Sd ? "The SD card" : "The drive of " + pl.Target) + " has " + (Free(pl.Target) / 1e9).ToString("0.0", CultureInfo.InvariantCulture) + " GB free; about " + (need / 1e9).ToString("0.0", CultureInfo.InvariantCulture) + " GB is needed.");
            if (Free(work) < needWork) low.Add("The drive of setup's own folder (" + work + ") has " + (Free(work) / 1e9).ToString("0.0", CultureInfo.InvariantCulture) + " GB free; about " + (needWork / 1e9).ToString("0.0", CultureInfo.InvariantCulture) + " GB is needed.");
            if (low.Count > 0 && MessageBox.Show(this, string.Join("\r\n\r\n", low) + "\r\n\r\nStart anyway?", "KI Ultimate NX Setup", MessageBoxButtons.YesNo, MessageBoxIcon.Warning) != DialogResult.Yes) return;

            plan = pl; engine = new Engine(pl, info); started = DateTime.Now; logBox.Clear();
            worker = new Thread(engine.Run) { IsBackground = true }; worker.Start();
            Go(3); timer.Start();
        }

        void Tick()
        {
            runStatus.Text = engine.Status;
            bar.Value = Math.Max(0, Math.Min(1000, engine.Progress));
            runTime.Text = "Running for " + Span(DateTime.Now - started) + "     This part: " + Span(DateTime.Now - engine.StatusSince) +
                (plan.UseInstall ? "" : "     (the first time takes about 45 to 120 minutes; some parts show nothing new for 10 to 30 minutes)");
            string d = engine.Detail; runDetail.Text = string.IsNullOrEmpty(d) ? "" : "Now: " + d;
            StringBuilder b = new StringBuilder(); string l;
            while (engine.Lines.TryDequeue(out l)) b.Append(l).Append("\r\n");
            if (b.Length > 0)
            {
                if (logBox.TextLength > 200000) logBox.Text = logBox.Text.Substring(logBox.TextLength - 100000);
                logBox.AppendText(b.ToString());
            }
            if (engine.Finished) { timer.Stop(); Finish(); }
        }

        static string Span(TimeSpan t) { return (int)t.TotalHours + ":" + t.Minutes.ToString("00") + ":" + t.Seconds.ToString("00"); }

        void Finish()
        {
            Panel p = pages[4];
            openLog.Visible = engine.LogFile != null;
            if (engine.Ok)
            {
                doneTitle.Text = "KI Ultimate NX is ready";
                string where = plan.Dest == Dest.Sd ? "It is on your SD card (" + Path.Combine(plan.Target, "switch", "ki-ultimate") + ")." :
                    plan.Dest == Dest.Folder ? "It is in " + plan.Target + ". Copy the switch folder from there to the root of your SD card (let it replace older files)." :
                    "It is in " + plan.Target + ". Unzip it to the root of your SD card (let it replace older files).";
                doneText.Text = where + "\r\n" + engine.Summary + ", in " + Span(DateTime.Now - started) + ".\r\n\r\n" +
                    "Next:\r\n" +
                    "   1.  Put the SD card in your Switch.\r\n" +
                    "   2.  Open the homebrew menu by holding R while you start a game (not from the Album), so the port gets the full memory.\r\n" +
                    "   3.  Start KI Ultimate NX. The first start takes a few seconds longer.\r\n\r\n" +
                    "For a steady 60 fps on every stage, set the CPU to 1581 MHz (for example with sys-clk).\r\n" +
                    "Updates to the port come through Options \u203A Updates in the game. Run this setup again when a new KI Ultimate version is supported.\r\n\r\n" +
                    "What setup made comes from your own files: it is for your own use. Please do not share it.";
                openFolder.Visible = true;
            }
            else
            {
                doneTitle.Text = engine.Cancelled ? "Setup was stopped" : "Setup did not finish";
                doneText.Text = (engine.Cancelled ? "You stopped it." : engine.Error) + "\r\n\r\nRun setup again: it continues where it stopped, and files already made are kept.";
                openFolder.Visible = false;
            }
            Go(4);
        }

        // Stop: the work ends (the tools' processes too) and the last page says so; closing the window does the same and closes
        void StopRun()
        {
            if (engine == null || engine.Finished) return;
            if (MessageBox.Show(this, "Stop setup? You can run it again later: it continues where it stopped.", "KI Ultimate NX Setup", MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
            cancel.Enabled = false; runStatus.Text = "Stopping...";
            Engine en = engine;
            new Thread(en.Cancel) { IsBackground = true }.Start();
        }

        void OnClosing(object sender, FormClosingEventArgs e)
        {
            if (engine == null || engine.Finished) return;
            if (MessageBox.Show(this, "Stop setup? You can run it again later: it continues where it stopped.", "KI Ultimate NX Setup", MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) { e.Cancel = true; return; }
            Cursor = Cursors.WaitCursor; engine.Cancel();
            if (worker != null) worker.Join(15000);
        }
    }

    // ------------------------------------------------------------------------------------------------ start
    static class Program
    {
        public const string Version = "1";

        public static void Extract(string name, string dest)
        {
            using (Stream s = Assembly.GetExecutingAssembly().GetManifestResourceStream(name))
            {
                if (s == null) throw new Exception("This setup program was built without " + name + ".");
                byte[] b = new byte[s.Length]; int n = 0;
                while (n < b.Length) { int k = s.Read(b, n, b.Length - n); if (k <= 0) break; n += k; }
                if (File.Exists(dest) && new FileInfo(dest).Length == b.Length && File.ReadAllBytes(dest).SequenceEqual(b)) return;
                File.WriteAllBytes(dest, b);
            }
        }

        [STAThread]
        static int Main(string[] args)
        {
            Dictionary<string, string> a = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (string s in args)
            {
                string t = s.TrimStart('/', '-'); int eq = t.IndexOf('=');
                if (eq < 0) a[t] = ""; else a[t.Substring(0, eq)] = t.Substring(eq + 1).Trim('"');
            }
            string v;
            bool checkSig = true;
            if (a.TryGetValue("base", out v) && v.Length > 0) { Net.Base = v.EndsWith("/") ? v : v + "/"; if (a.ContainsKey("nosig")) checkSig = false; }
            string work = a.TryGetValue("work", out v) && v.Length > 0 ? Path.GetFullPath(v) : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "KI Ultimate NX");
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.ThreadException += (s, e) => MessageBox.Show(e.Exception.Message, "KI Ultimate NX Setup", MessageBoxButtons.OK, MessageBoxIcon.Error);
            Application.Run(new Wizard(work, checkSig));
            return 0;
        }
    }
}
