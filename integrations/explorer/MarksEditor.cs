using Microsoft.Win32.SafeHandles;
using System;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;
using Json = System.Collections.Generic.Dictionary<string, object>;

namespace Pinloom.Explorer
{
    sealed class MarksEditor : Form
    {
        readonly MarksClient client;
        readonly string path;
        readonly TextBox name = new TextBox(), aliases = ListBox(), tags = ListBox(), anchor = new TextBox();
        readonly CheckBox pin = new CheckBox { Text = "置顶", AutoSize = true };
        readonly Label status = new Label { AutoSize = true, MaximumSize = new Size(475, 0) };
        readonly Button save = new Button { AutoSize = true, Enabled = false };
        readonly Button reload = new Button { Text = "重新读取", AutoSize = true, Visible = false };
        Json current;
        bool saving;

        static TextBox ListBox() { return new TextBox { Multiline = true, Height = 52, ScrollBars = ScrollBars.Vertical, AcceptsReturn = true }; }
        static string[] Lines(TextBox box) {
            return box.Lines.Select(s => s.Trim()).Where(s => s.Length != 0).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        }
        public MarksEditor(MarksClient client, string path, int index, int count)
        {
            this.client = client;
            this.path = path;
            Text = "Pinloom 标记" + (count == 1 ? "" : String.Format(" ({0}/{1})", index + 1, count));
            Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
            Font = SystemFonts.MessageBoxFont;
            AutoScaleMode = AutoScaleMode.Dpi;
            AutoSize = true;
            AutoSizeMode = AutoSizeMode.GrowAndShrink;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            StartPosition = FormStartPosition.CenterScreen;
            MaximizeBox = false;
            MinimizeBox = false;
            var table = new TableLayoutPanel { AutoSize = true, Padding = new Padding(14), ColumnCount = 2, Dock = DockStyle.Fill };
            table.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            table.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 360));
            Controls.Add(table);
            AddRow(table, "位置", new Label { Text = path, AutoSize = true, MaximumSize = new Size(350, 0), UseMnemonic = false });
            AddRow(table, "名称", name);
            AddRow(table, "别名（每行一个）", aliases);
            AddRow(table, "标签（每行一个）", tags);
            if (File.Exists(path)) AddRow(table, "新增整文件锚点", anchor);
            AddRow(table, "", pin);
            table.Controls.Add(status, 0, table.RowCount++);
            table.SetColumnSpan(status, 2);
            var buttons = new FlowLayoutPanel { AutoSize = true, FlowDirection = FlowDirection.RightToLeft, Dock = DockStyle.Fill };
            var cancel = new Button { Text = count == 1 ? "取消" : "取消剩余项", AutoSize = true, DialogResult = DialogResult.Cancel };
            buttons.Controls.Add(cancel);
            save.Text = index + 1 < count ? "保存并继续" : "保存";
            buttons.Controls.Add(save);
            if (index + 1 < count) buttons.Controls.Add(new Button { Text = "跳过此项", AutoSize = true, DialogResult = DialogResult.Ignore });
            buttons.Controls.Add(reload);
            table.Controls.Add(buttons, 0, table.RowCount++);
            table.SetColumnSpan(buttons, 2);
            AcceptButton = save;
            CancelButton = cancel;
            Shown += async delegate { Activate(); await LoadItem(); };
            reload.Click += async delegate { await LoadItem(); };
            save.Click += async delegate { await SaveItem(); };
            FormClosing += delegate(object sender, FormClosingEventArgs e) { if (saving) e.Cancel = true; };
        }

        static void AddRow(TableLayoutPanel table, string label, Control input)
        {
            int row = table.RowCount++;
            table.Controls.Add(new Label { Text = label, AutoSize = true, Anchor = AnchorStyles.Left, Margin = new Padding(3, 6, 10, 6) }, 0, row);
            input.Dock = DockStyle.Fill;
            table.Controls.Add(input, 1, row);
        }
        void Editable(bool enabled)
        {
            foreach (var c in new Control[] { name, tags, aliases, pin, anchor, save }) c.Enabled = enabled;
        }
        async Task LoadItem()
        {
            Editable(false);
            reload.Visible = false;
            status.Text = "正在读取标记…";
            try {
                var item = await Task.Run(() => client.Lookup(path));
                if (IsDisposed) return;
                if (item != null && (bool)item["deleted"]) throw new IOException("此项在 Pinloom 回收站中，请先恢复。");
                current = item;
                name.Text = item == null ? (Directory.Exists(path) ? new DirectoryInfo(path).Name : Path.GetFileNameWithoutExtension(path)) : (string)item["title"];
                if (String.IsNullOrWhiteSpace(name.Text)) name.Text = Path.GetFileName(path);
                if (String.IsNullOrWhiteSpace(name.Text)) name.Text = path;
                aliases.Lines = MarksClient.Values(item, "aliases");
                tags.Lines = MarksClient.Values(item, "tags");
                pin.Checked = item != null && (bool)item["pinned"];
                anchor.Clear();
                status.Text = "";
                Editable(true);
                tags.Focus();
            } catch (Exception e) {
                if (!IsDisposed) { status.Text = e.Message; reload.Visible = true; }
            }
        }
        async Task SaveItem()
        {
            var title = name.Text.Trim();
            if (title.Length == 0) { status.Text = "请输入名称。"; name.Focus(); return; }
            var aliasList = Lines(aliases);
            var tagList = Lines(tags);
            var anchorName = anchor.Text.Trim();
            var pinned = pin.Checked;
            saving = true;
            Editable(false);
            reload.Visible = false;
            status.Text = "正在保存…";
            try {
                await Task.Run(() => client.Save(path, ref current, title, aliasList, tagList, pinned, anchorName));
                saving = false;
                DialogResult = DialogResult.OK;
            } catch (Exception e) {
                saving = false;
                Editable(true);
                status.Text = e.Message;
                var error = e as CommandError;
                if (error != null && error.Code == "version_conflict") {
                    status.Text = "标记已在其他窗口中更改。请重新读取后再编辑。";
                    save.Enabled = false;
                }
                reload.Visible = true;
            }
        }

        [STAThread]
        static void Main(string[] args)
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            try {
                string library = null, cli = null;
                string[] paths;
                if (args.Length == 2 && args[0] == "--selection-handle") {
                    using (var handle = new SafeFileHandle(new IntPtr(Int64.Parse(args[1])), true))
                    using (var file = new FileStream(handle, FileAccess.Read))
                    using (var reader = new StreamReader(file, Encoding.Unicode, false))
                        paths = reader.ReadToEnd().Split(new[] { '\0' }, StringSplitOptions.RemoveEmptyEntries);
                } else {
                    if (args.Length >= 3 && args[0] == "--cli") { cli = Path.GetFullPath(args[1]); args = args.Skip(2).ToArray(); }
                    if (args.Length >= 3 && args[0] == "--library") { library = Path.GetFullPath(args[1]); args = args.Skip(2).ToArray(); }
                    if (args.Length < 2 || args[0] != "--") throw new ArgumentException("请在资源管理器中选中文件或文件夹，然后选择“Pinloom 标记…”。");
                    paths = args.Skip(1).ToArray();
                }
                paths = paths.Select(Path.GetFullPath).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
                var client = new MarksClient(library, cli);
                for (int i = 0; i < paths.Length; ++i)
                    using (var editor = new MarksEditor(client, paths[i], i, paths.Length))
                        if (editor.ShowDialog() == DialogResult.Cancel) break;
            } catch (Exception e) { MessageBox.Show(e.Message, "Pinloom 标记", MessageBoxButtons.OK, MessageBoxIcon.Error); }
        }
    }
}
