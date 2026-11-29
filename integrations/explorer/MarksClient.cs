using Microsoft.Win32;
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Web.Script.Serialization;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace Pinloom.Explorer
{
    sealed class CommandError : Exception
    {
        public readonly string Code;
        public readonly Json Details;
        public CommandError(Json error) : base((string)error["message"])
        {
            Code = (string)error["code"];
            Details = (Json)error["details"];
        }
    }

    sealed class MarksClient
    {
        readonly string cli;
        readonly string library;
        bool legacy;

        public MarksClient(string explicitLibrary, string explicitCli)
        {
            cli = explicitCli ?? Registry.GetValue(@"HKEY_CURRENT_USER\Software\Pinloom\ExplorerMenu", "CliPath", null) as string;
            if (String.IsNullOrEmpty(cli) || !Path.IsPathRooted(cli) || !File.Exists(cli))
                throw new IOException("找不到 Pinloom。请从当前 Pinloom 目录重新注册右键菜单。");
            library = explicitLibrary ?? (string)Run("session.resolve", new Json())["library"];
        }

        static string Quote(string value)
        {
            // Windows paths cannot contain quotes. Double trailing separators before the closing quote.
            if (value.IndexOf('"') >= 0) throw new ArgumentException("路径中包含无效引号。");
            return "\"" + value + new string('\\', value.Length - value.TrimEnd('\\').Length) + "\"";
        }

        Json Run(string method, Json parameters)
        {
            var json = new JavaScriptSerializer { MaxJsonLength = 8 * 1024 * 1024 };
            var info = new ProcessStartInfo(cli, method + (library == null ? "" : " --library " + Quote(library)) + " --input -") {
                UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = Path.GetDirectoryName(cli),
                RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8
            };
            using (var process = Process.Start(info)) {
                var output = process.StandardOutput.ReadToEndAsync();
                var errors = process.StandardError.ReadToEndAsync();
                if (method != "session.resolve") {
                    var bytes = Encoding.UTF8.GetBytes(json.Serialize(parameters));
                    process.StandardInput.BaseStream.Write(bytes, 0, bytes.Length);
                }
                process.StandardInput.Close();
                process.WaitForExit();
                if (String.IsNullOrWhiteSpace(output.Result))
                    throw new IOException("Pinloom 未返回结果。" + errors.Result);
                var reply = json.Deserialize<Json>(output.Result);
                if (!(bool)reply["ok"]) throw new CommandError((Json)reply["error"]);
                return (Json)reply["result"];
            }
        }

        bool IsNewLibrary()
        {
            return !File.Exists(Path.Combine(library, "pinloom.sqlite3")) &&
                   !File.Exists(Path.Combine(library, "pinloom_clip.sqlite3"));
        }

        public Json Lookup(string path)
        {
            if (!File.Exists(path) && !Directory.Exists(path)) throw new FileNotFoundException("所选路径不存在。", path);
            if (IsNewLibrary()) return null;
            if (!legacy) {
                try {
                    var reply = Run("inbox.lookup", new Json { {"path", path} });
                    return (bool)reply["exists"] ? (Json)reply["resource"] : null;
                } catch (CommandError error) {
                    if (error.Code != "unknown_method") throw;
                    legacy = true;
                }
            }
            // 0.4.23 exposes its exact path resolver through inbox.add's read-only preview.
            // Use the version from that resolver, including for older, non-path-derived resource IDs.
            var preview = new Json { {"path", path}, {"ifVersion", "absent"}, {"dryRun", true} };
            try { Run("inbox.add", preview); return null; }
            catch (CommandError error) {
                if (error.Code != "version_conflict") throw;
                preview["ifVersion"] = error.Details["currentVersion"];
            }
            var found = Run("inbox.add", preview);
            var item = Run("resource.get", new Json { {"id", found["resourceId"]} });
            var location = (string)item["location"];
            Uri uri;
            if (location.StartsWith("file:", StringComparison.OrdinalIgnoreCase) && Uri.TryCreate(location, UriKind.Absolute, out uri))
                location = uri.LocalPath;
            if (!String.Equals(Path.GetFullPath(location).TrimEnd('\\'), Path.GetFullPath(path).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase))
                throw new IOException("旧版 Pinloom 已把此标记重新关联到其他路径。请使用新版 Pinloom 编辑此项。");
            return item;
        }

        public static string[] Values(Json item, string key)
        {
            if (item == null) return new string[0];
            return ((System.Collections.IEnumerable)item[key]).Cast<string>().ToArray();
        }

        public void Save(string path, ref Json item, string name, string[] aliases, string[] tags, bool pinned, string anchor)
        {
            if (!File.Exists(path) && !Directory.Exists(path)) throw new IOException("所选路径已移动或删除。");
            if (IsNewLibrary()) Run("library.init", new Json());
            var mark = new Json { {"path", path}, {"name", name}, {"aliases", aliases}, {"tags", tags},
                {"pinned", pinned}, {"anchorName", anchor}, {"ifVersion", item == null ? "absent" : item["version"]} };
            if (!legacy) {
                try { item = Run("inbox.mark", mark); return; }
                catch (CommandError error) {
                    if (error.Code != "unknown_method") throw;
                    legacy = true;
                }
            }
            if (item == null) { item = Run("inbox.add", mark); return; }
            var oldAliases = Values(item, "aliases");
            var oldTags = Values(item, "tags");
            bool additive = oldAliases.All(a => aliases.Contains(a)) && oldTags.All(t => tags.Contains(t))
                         && (!(bool)item["pinned"] || pinned);
            if (anchor.Length != 0 && additive) { item = Run("inbox.add", mark); return; }
            bool changed = name != (string)item["title"] || !aliases.SequenceEqual(oldAliases)
                        || !tags.SequenceEqual(oldTags) || pinned != (bool)item["pinned"];
            if (changed) {
                var update = new Json { {"id", item["id"]}, {"title", name}, {"aliases", aliases},
                    {"tags", tags}, {"pinned", pinned}, {"ifVersion", item["version"]} };
                item = Run("resource.update", update);
            }
            if (anchor.Length != 0) {
                try {
                    item = Run("inbox.add", new Json { {"path", path}, {"ifVersion", item["version"]}, {"anchorName", anchor} });
                } catch (Exception e) {
                    if (!changed) throw;
                    throw new IOException("文件标记已保存，锚点尚未保存。请检查锚点名称后重试。\n" + e.Message, e);
                }
            }
        }
    }
}
