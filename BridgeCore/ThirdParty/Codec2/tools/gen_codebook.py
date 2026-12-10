# Re-implementation of codec2's generate_codebook.c (same output format), so the
# downloaded generator program never has to be executed.
import re, sys, math

NUM = re.compile(r'[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?')


def load(path):
    toks = []
    for line in open(path, encoding='latin-1'):
        line = line.split('#', 1)[0]
        toks += NUM.findall(line)
    k, m = int(float(toks[0])), int(float(toks[1]))
    vals = [float(t) for t in toks[2:2 + k * m]]
    assert len(vals) == k * m, (path, len(vals), k * m)
    return k, m, vals


def main(out, name, files):
    cbs = [load(f) for f in files]
    w = []
    w.append('/* THIS IS A GENERATED FILE. Edit generate_codebook.c and its input */\n\n'
             '/*\n * This intermediary file and the files that used to create it are under \n'
             ' * The LGPL. See the file COPYING.\n */\n\n#include "defines.h"\n\n')
    for i, (k, m, vals) in enumerate(cbs):
        w.append('  /* %s */\n' % files[i])
        w.append('#ifdef __EMBEDDED__\nstatic const float codes%d[] = {\n#else\nstatic float codes%d[] = {\n#endif\n' % (i, i))
        n = k * m
        for j, v in enumerate(vals):
            w.append('  %g' % v)
            if j < n - 1:
                w.append(',')
            if (j + 1) % k == 0:
                w.append('\n')
        w.append('};\n')
    w.append('\nconst struct lsp_codebook %s[] = {\n' % name)
    for i, (k, m, vals) in enumerate(cbs):
        w.append('  /* %s */\n  {\n    %d,\n    %d,\n    %d,\n    codes%d\n  },\n'
                 % (files[i], k, int(round(math.log(m) / math.log(2))), m, i))
    w.append('  { 0, 0, 0, 0 }\n};\n')
    open(out, 'w', newline='\n').write(''.join(w))


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2], sys.argv[3:])
