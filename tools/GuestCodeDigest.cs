using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Threading.Tasks;

public static class GuestCodeDigest
{
    const string Marker = "\nDEFINE_REX_FUNC(";

    // One line for each 64 KiB of guest addresses: the page, how many functions start in it and a hash of their code.
    public static string[] Run(string[] files, int workers)
    {
        var functions = new List<KeyValuePair<string, string>>();
        Parallel.ForEach(files, new ParallelOptions { MaxDegreeOfParallelism = workers }, file =>
        {
            var found = new List<KeyValuePair<string, string>>();
            string text = "\n" + File.ReadAllText(file).Replace("\r", "");
            using (var sha = SHA256.Create())
            {
                int at = text.IndexOf(Marker, StringComparison.Ordinal);
                while (at >= 0)
                {
                    int next = text.IndexOf(Marker, at + 1, StringComparison.Ordinal);
                    string body = text.Substring(at + 1, (next < 0 ? text.Length : next) - at - 1).TrimEnd('\n');
                    int open = Marker.Length - 1;
                    string name = body.Substring(open, body.IndexOf(')', open) - open);
                    found.Add(new KeyValuePair<string, string>(name, Hex(sha.ComputeHash(Encoding.UTF8.GetBytes(body)))));
                    at = next;
                }
            }
            lock (functions) functions.AddRange(found);
        });
        using (var sha = SHA256.Create())
        {
            return functions.GroupBy(function => Page(function.Key), StringComparer.Ordinal)
                .OrderBy(page => page.Key, StringComparer.Ordinal)
                .Select(page =>
                {
                    var lines = page.OrderBy(function => function.Key, StringComparer.Ordinal).Select(function => function.Key + " " + function.Value);
                    return page.Key + " " + page.Count() + " " + Hex(sha.ComputeHash(Encoding.UTF8.GetBytes(string.Join("\n", lines)))).Substring(0, 24);
                }).ToArray();
        }
    }

    static string Page(string name)
    {
        int at = name.LastIndexOf("sub_", StringComparison.Ordinal);
        uint address;
        return at >= 0 && uint.TryParse(name.Substring(at + 4), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out address)
            ? (address >> 16).ToString("X4") : "named";
    }

    static string Hex(byte[] bytes) { return BitConverter.ToString(bytes).Replace("-", "").ToLowerInvariant(); }
}
