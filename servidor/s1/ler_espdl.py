"""Lê um modelo .espdl (formato EDL2 do ESP-DL) e expõe grafo, inicializadores e expoentes."""
import struct
import sys
from collections import Counter
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).parent / "gen"))
from espdl.Model import Model  # noqa: E402

DTYPES = {1: np.float32, 2: np.uint8, 3: np.int8, 4: np.uint16, 5: np.int16, 6: np.int32, 7: np.int64}


def carregar(caminho):
    dados = Path(caminho).read_bytes()
    assert dados[:4] == b"EDL2", dados[:4]
    tamanho = struct.unpack_from("<I", dados, 8)[0]
    return Model.GetRootAs(dados[16:16 + tamanho], 0)


def s(b):
    return b.decode() if isinstance(b, bytes) else b


def tensor_np(t):
    dims = [t.Dims(i) for i in range(t.DimsLength())]
    dt = DTYPES[t.DataType()]
    n = t.RawDataLength()
    if n:
        raw = bytearray()
        for i in range(n):
            ab = t.RawData(i)
            raw += bytes(ab.Bytes(j) for j in range(16))
        cnt = int(np.prod(dims)) if dims else 1
        arr = np.frombuffer(bytes(raw), dtype=dt)[:cnt]
    elif t.FloatDataLength():
        arr = np.array([t.FloatData(i) for i in range(t.FloatDataLength())], np.float32)
    elif t.Int64DataLength():
        arr = np.array([t.Int64Data(i) for i in range(t.Int64DataLength())], np.int64)
    elif t.Int32DataLength():
        arr = np.array([t.Int32Data(i) for i in range(t.Int32DataLength())], np.int32)
    else:
        arr = np.zeros(0, dt)
    exps = [t.Exponents(i) for i in range(t.ExponentsLength())]
    return arr.reshape(dims) if dims and arr.size == np.prod(dims) else arr, exps


def atributos(no):
    out = {}
    for i in range(no.AttributeLength()):
        a = no.Attribute(i)
        tp = a.AttrType()
        nome = s(a.Name())
        if tp == 1:
            out[nome] = a.F().F()
        elif tp == 2:
            out[nome] = a.I().I()
        elif tp == 3:
            out[nome] = s(bytes(a.S(j) for j in range(a.SLength())))
        elif tp == 6:
            out[nome] = [a.Floats(j) for j in range(a.FloatsLength())]
        elif tp == 7:
            out[nome] = [a.Ints(j) for j in range(a.IntsLength())]
        elif tp == 4:
            out[nome] = tensor_np(a.T())
        else:
            out[nome] = f"<tipo {tp}>"
    return out


def grafo(modelo):
    g = modelo.Graph()
    inits = {}
    for i in range(g.InitializerLength()):
        t = g.Initializer(i)
        inits[s(t.Name())] = tensor_np(t)
    exps = {}
    for lista in (g.Input, g.Output, g.ValueInfo):
        n = {g.Input: g.InputLength, g.Output: g.OutputLength, g.ValueInfo: g.ValueInfoLength}[lista]()
        for i in range(n):
            v = lista(i)
            exps[s(v.Name())] = [v.Exponents(j) for j in range(v.ExponentsLength())]
    nos = []
    for i in range(g.NodeLength()):
        no = g.Node(i)
        nos.append(dict(op=s(no.OpType()), nome=s(no.Name()),
                        ent=[s(no.Input(j)) for j in range(no.InputLength())],
                        sai=[s(no.Output(j)) for j in range(no.OutputLength())],
                        attr=atributos(no)))
    entradas = [s(g.Input(i).Name()) for i in range(g.InputLength())]
    saidas = [s(g.Output(i).Name()) for i in range(g.OutputLength())]
    return nos, inits, exps, entradas, saidas


if __name__ == "__main__":
    m = carregar(sys.argv[1])
    nos, inits, exps, ent, sai = grafo(m)
    print("entradas", ent, [exps.get(e) for e in ent], "saidas", sai, [exps.get(e) for e in sai])
    print(Counter(n["op"] for n in nos))
    for n in nos[:6] + nos[-6:]:
        print(n["op"], n["ent"], n["sai"], {k: (v if not isinstance(v, tuple) else ("T", v[0].shape, v[1])) for k, v in n["attr"].items()})
    for k in list(inits)[:6]:
        a, e = inits[k]
        print(k, a.dtype, a.shape, e[:3])
