#!/usr/bin/env python3
"""Reads the target -> files lists out of an Xcode project (project.pbxproj).

  pbxproj.py project.xcodeproj              the targets
  pbxproj.py project.xcodeproj target       its sources and headers
"""
import os, re, sys

TOKEN = re.compile(r'\s+|//[^\n]*|/\*.*?\*/|("(?:\\.|[^"\\])*")|([A-Za-z0-9_./$:@~+-]+)|([{}()=;,])', re.S)


def parse(text):
    toks = []
    pos = 0
    while pos < len(text):
        m = TOKEN.match(text, pos)
        if not m:
            raise ValueError(f'{text[pos:pos + 40]!r}')
        pos = m.end()
        if m[1]:
            toks.append(('s', re.sub(r'\\(.)', lambda e: {'n': '\n', 't': '\t'}.get(e[1], e[1]), m[1][1:-1])))
        elif m[2]:
            toks.append(('s', m[2]))
        elif m[3]:
            toks.append((m[3], m[3]))
    i = 0

    def value():
        nonlocal i
        k, v = toks[i]
        i += 1
        if k == 's':
            return v
        if k == '{':
            d = {}
            while toks[i][0] != '}':
                key = toks[i][1]
                i += 2                          # key =
                d[key] = value()
                i += 1                          # ;
            i += 1
            return d
        if k == '(':
            a = []
            while toks[i][0] != ')':
                a.append(value())
                if toks[i][0] == ',':
                    i += 1
            i += 1
            return a
        raise ValueError(k)
    return value()


class Project:
    def __init__(self, path):
        self.top = os.path.dirname(os.path.abspath(path))
        self.o = parse(open(os.path.join(path, 'project.pbxproj')).read())['objects']
        self.parent = {}
        for k, v in self.o.items():
            for c in v.get('children', []):
                self.parent[c] = k

    def path(self, ref):
        """The path of a file reference, relative to the project."""
        parts = []
        while ref:
            v = self.o[ref]
            p = v.get('path')
            if p:
                parts.insert(0, p)
            tree = v.get('sourceTree')
            if tree != '<group>':
                return os.path.normpath('/'.join(parts)) if tree == 'SOURCE_ROOT' else f'${tree}/' + '/'.join(parts)
            ref = self.parent.get(ref)
        return os.path.normpath('/'.join(parts)) if parts else ''

    def targets(self):
        return {v['name']: k for k, v in self.o.items() if v['isa'].endswith('Target')}

    def files(self, target):
        """Yields (phase, path, settings) for a target's build phases."""
        t = self.o[self.targets()[target]]
        for ph in t.get('buildPhases', []):
            p = self.o[ph]
            for bf in p.get('files', []):
                b = self.o.get(bf, {})
                ref = b.get('fileRef')
                if ref and ref in self.o:
                    if self.o[ref]['isa'] == 'PBXVariantGroup':
                        continue
                    yield p['isa'][3:-10], self.path(ref), b.get('settings', {})

    def sources(self, target):
        return [(p, s.get('COMPILER_FLAGS', '')) for ph, p, s in self.files(target) if ph == 'Sources']

    def settings(self, target):
        t = self.o[self.targets()[target]]
        out = {}
        for c in self.o[t['buildConfigurationList']]['buildConfigurations']:
            out[self.o[c]['name']] = self.o[c]['buildSettings']
        return out


if __name__ == '__main__':
    p = Project(sys.argv[1])
    if len(sys.argv) < 3:
        for t in p.targets():
            print(t, len(p.sources(t)))
    else:
        for ph, path, s in p.files(sys.argv[2]):
            print(ph, path, ' '.join(f'{k}={v}' for k, v in s.items()))
        if len(sys.argv) > 3:
            import pprint
            pprint.pprint(p.settings(sys.argv[2]))
