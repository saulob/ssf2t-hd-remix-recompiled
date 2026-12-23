using System;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;

public static class GuestSymbolPrefix
{
    // Writes each file to targetDir with the prefix before every match of the rules. Returns null, or the name that slipped through.
    public static string Run(string[] files, string targetDir, string prefix, string[] rules, string leftover, string globals, int workers)
    {
        const RegexOptions options = RegexOptions.Compiled | RegexOptions.CultureInvariant;
        var utf8 = new UTF8Encoding(false);
        var replacements = rules.Select(rule => new Regex(rule, options)).ToArray();
        var definitions = new Regex(leftover, options | RegexOptions.Multiline);
        var fileScope = new Regex(globals, options | RegexOptions.Multiline);
        var functionsOnly = new Regex(@"_(recomp|funcs)\.\d+\.", options);
        string failure = null;

        var largestFirst = files.OrderByDescending(file => new FileInfo(file).Length).ToArray();
        Parallel.ForEach(System.Collections.Concurrent.Partitioner.Create(largestFirst, true), new ParallelOptions { MaxDegreeOfParallelism = workers }, (file, state) =>
        {
            string name = Path.GetFileName(file);
            string text = File.ReadAllText(file, utf8);
            foreach (var rule in replacements) text = rule.Replace(text, prefix + "$0");
            Match kept = definitions.Match(text);
            if (!kept.Success && !functionsOnly.IsMatch(name)) kept = fileScope.Match(text);
            if (kept.Success)
            {
                System.Threading.Interlocked.CompareExchange(ref failure, name + ": " + kept.Value + " kept its unprefixed name", null);
                state.Stop();
                return;
            }
            File.WriteAllText(Path.Combine(targetDir, name), text, utf8);
        });
        return failure;
    }
}
