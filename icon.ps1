# Draws Frame.ico: two letters on a dark tile with a thin coloured line around it. Every size is drawn on its own,
# with the straight strokes on whole pixels, so that the small ones stay sharp.
param([string]$Out = "$PSScriptRoot\Frame.ico", [string]$Preview)
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
public static class Tile {
    static GraphicsPath Round(float x, float y, float w, float h, float r) {
        var p = new GraphicsPath();
        p.AddArc(x, y, 2 * r, 2 * r, 180, 90);
        p.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
        p.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
        p.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
        p.CloseFigure();
        return p;
    }
    // Pixels: height of the letters, thickness of upright and level strokes, widths of the letters, the gap between them.
    static readonly Dictionary<int, int[]> small = new Dictionary<int, int[]> {
        {16, new[]{8, 2, 2, 5, 6, 1}}, {20, new[]{10, 2, 2, 6, 7, 1}}, {24, new[]{12, 3, 2, 6, 9, 1}},
        {32, new[]{14, 3, 3, 8, 10, 2}}, {40, new[]{16, 4, 3, 10, 12, 2}}, {48, new[]{18, 4, 4, 12, 14, 2}}
    };
    public static Bitmap Draw(int n) {
        int[] m;
        if (!small.TryGetValue(n, out m)) {
            Func<double, int> part = v => (int)Math.Round(v * n);
            m = new[]{part(.3), part(.068), part(.057), part(.21), part(.245), part(.035)};
        }
        int high = m[0], stem = m[1], bar = m[2], wideF = m[3], wideR = m[4], gap = m[5];
        // The line takes the same part of every size. Where that is less than a pixel, it is one pixel wide but weaker.
        float share = n * .0122f, edge = Math.Max(1, share), strength = Math.Max(.4f, Math.Min(1, share));
        const int s = 8;
        var large = new Bitmap(n * s, n * s, PixelFormat.Format32bppPArgb);
        using (var g = Graphics.FromImage(large)) {
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            g.ScaleTransform(s, s);
            float r = n * .19f;
            using (var ring = Round(0, 0, n, n, r)) using (var inner = Round(edge, edge, n - 2 * edge, n - 2 * edge, r - edge))
            using (var dark = new SolidBrush(Color.FromArgb(17, 21, 29))) using (var rainbow = new LinearGradientBrush(new RectangleF(-1, 0, n + 2, n), Color.Black, Color.Black, 0f)) {
                g.FillPath(dark, ring);
                int cover = (int)(strength * 255 + .5f);
                rainbow.InterpolationColors = new ColorBlend(3) {
                    Colors = new[]{Color.FromArgb(cover, 56, 176, 212), Color.FromArgb(cover, 204, 77, 197), Color.FromArgb(cover, 204, 227, 53)}, Positions = new[]{0f, .5f, 1f}};
                ring.AddPath(inner, false);
                g.FillPath(rainbow, ring);
            }
            float x = (n - wideF - gap - wideR) / 2, y = (n - high) / 2;
            using (var white = new SolidBrush(Color.FromArgb(250, 250, 250))) {
                int middle = (int)Math.Round(high * .43 - bar * .1);
                g.FillRectangle(white, x, y, stem, high);
                g.FillRectangle(white, x, y, wideF, bar);
                g.FillRectangle(white, x, y + middle, wideF - Math.Max(n < 24 ? 0 : 1, wideF / 12), bar);
            }
            x += wideF + gap;
            using (var green = new SolidBrush(Color.FromArgb(145, 199, 80)))
            using (var letter = new GraphicsPath(FillMode.Winding))
            using (var hole = new GraphicsPath()) {
                float bowl = (float)Math.Round(high * .66), radius = bowl / 2, inner = radius - bar, far = wideR - radius - (n < 40 ? 0 : wideR * .03f);
                letter.AddLine(x, y, x + far, y);
                letter.AddArc(x + far - radius, y, bowl, bowl, 270, 180);
                letter.AddLine(x + far, y + bowl, x, y + bowl);
                letter.CloseFigure();
                letter.AddRectangle(new RectangleF(x, y, stem, high));
                float foot = stem * 1.2f, from = x + stem + (wideR - stem - foot) * .45f;
                letter.AddPolygon(new[]{new PointF(from, y + bowl - bar * .6f), new PointF(from + foot, y + bowl - bar * .6f), new PointF(x + wideR, y + high), new PointF(x + wideR - foot, y + high)});
                hole.AddLine(x + stem, y + bar, x + far, y + bar);
                hole.AddArc(x + far - inner, y + bar, 2 * inner, 2 * inner, 270, 180);
                hole.AddLine(x + far, y + bowl - bar, x + stem, y + bowl - bar);
                hole.CloseFigure();
                g.FillPath(green, letter);
                using (var dark = new SolidBrush(Color.FromArgb(17, 21, 29))) g.FillPath(dark, hole);
            }
        }
        var tile = new Bitmap(n, n, PixelFormat.Format32bppPArgb);
        // The plain average of the finer picture. The filters of GDI+ would blur the edges.
        var fine = large.LockBits(new Rectangle(0, 0, n * s, n * s), ImageLockMode.ReadOnly, PixelFormat.Format32bppPArgb);
        var to = tile.LockBits(new Rectangle(0, 0, n, n), ImageLockMode.WriteOnly, PixelFormat.Format32bppPArgb);
        var source = new byte[fine.Stride * n * s];
        var target = new byte[to.Stride * n];
        System.Runtime.InteropServices.Marshal.Copy(fine.Scan0, source, 0, source.Length);
        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) for (int c = 0; c < 4; c++) {
            int sum = 0;
            for (int j = 0; j < s; j++) for (int i = 0; i < s; i++) sum += source[(y * s + j) * fine.Stride + (x * s + i) * 4 + c];
            target[y * to.Stride + x * 4 + c] = (byte)((sum + s * s / 2) / (s * s));
        }
        System.Runtime.InteropServices.Marshal.Copy(target, 0, to.Scan0, target.Length);
        large.UnlockBits(fine);
        tile.UnlockBits(to);
        large.Dispose();
        return tile;
    }
    // Older programs read only pictures that are not packed, so the small ones stay plain.
    static byte[] Pack(int n) {
        using (var tile = Draw(n)) using (var plain = tile.Clone(new Rectangle(0, 0, n, n), PixelFormat.Format32bppArgb)) using (var m = new MemoryStream()) {
            if (n > 48) {
                plain.Save(m, ImageFormat.Png);
                return m.ToArray();
            }
            var w = new BinaryWriter(m);
            int line = (n + 31) / 32 * 4;
            foreach (int v in new[]{40, n, 2 * n, 32 << 16 | 1, 0, n * n * 4 + line * n, 0, 0, 0, 0}) w.Write(v);
            for (int y = n - 1; y >= 0; y--) for (int x = 0; x < n; x++) w.Write(plain.GetPixel(x, y).ToArgb());
            for (int y = n - 1; y >= 0; y--) {
                var clear = new byte[line];
                for (int x = 0; x < n; x++) if (plain.GetPixel(x, y).A < 128) clear[x / 8] |= (byte)(128 >> x % 8);
                w.Write(clear);
            }
            return m.ToArray();
        }
    }
    public static void Save(string path, int[] sizes) {
        var pictures = new List<byte[]>();
        foreach (int n in sizes) pictures.Add(Pack(n));
        using (var w = new BinaryWriter(File.Create(path))) {
            w.Write((short)0); w.Write((short)1); w.Write((short)sizes.Length);
            int at = 6 + 16 * sizes.Length;
            for (int i = 0; i < sizes.Length; i++) {
                w.Write((byte)(sizes[i] % 256)); w.Write((byte)(sizes[i] % 256)); w.Write((short)0); w.Write((short)1); w.Write((short)32);
                w.Write(pictures[i].Length); w.Write(at);
                at += pictures[i].Length;
            }
            foreach (var p in pictures) w.Write(p);
        }
    }
    // All sizes beside each other, and the small ones enlarged, to look at.
    public static void Sheet(string path, int[] sizes) {
        using (var sheet = new Bitmap(1500, 640)) using (var g = Graphics.FromImage(sheet)) {
            g.Clear(Color.FromArgb(32, 32, 32));
            g.FillRectangle(Brushes.Gainsboro, 0, 300, 1500, 20);
            int x = 10;
            foreach (int n in sizes) using (var b = Draw(n)) { g.DrawImage(b, x, 10, n, n); x += n + 14; }
            g.InterpolationMode = InterpolationMode.NearestNeighbor;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            x = 10;
            foreach (int n in sizes) { if (n > 48) continue; using (var b = Draw(n)) { int k = n < 32 ? 10 : 6; g.DrawImage(b, new Rectangle(x, 335, n * k, n * k), 0, 0, n, n, GraphicsUnit.Pixel); x += n * k + 14; } }
            sheet.Save(path, ImageFormat.Png);
        }
    }
}
'@
$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
if ($Preview) { [Tile]::Sheet($Preview, $sizes) } else { [Tile]::Save($Out, $sizes) }
