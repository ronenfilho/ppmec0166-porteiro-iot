"""Exporta os .espdl do ESP-DL para ONNX e executa no ONNX Runtime (variantes P4 e P5 do X2).

P4 (qdq=False): grafo float com os pesos desquantizados.
P5 (qdq=True): QuantizeLinear/DequantizeLinear depois de cada tensor, com escala 2^expoente e ponto zero 0 (int8).
O resultado é numericamente igual ao executor int8 do s1/mfn_esp.py: o arredondamento é o mesmo (metade para o par)
e a saturação também.
A interface (saidas, expoente) é a mesma do ModeloEsp, para o PipelineEsp usar qualquer um dos dois.
"""
import sys
from pathlib import Path

import numpy as np
import onnx
import onnxruntime as ort
import torch
from onnx import TensorProto, helper, numpy_helper

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "s1"))
from ler_espdl import carregar, grafo  # noqa: E402
from mfn_esp import filtro_oihw  # noqa: E402


def exportar(caminho, qdq=False, forma_entrada=None):
    nos, inits, exps, ent, sai = grafo(carregar(caminho))
    p = {k: (a.astype(np.float32) * 2.0 ** e[0] if e else a.astype(np.float32)) for k, (a, e) in inits.items()}
    ini, nodes, cont = [], [], [0]

    def nome(base):
        cont[0] += 1
        return f"{base}__{cont[0]}"

    def requant(t, chave):
        """Requantiza o tensor t (nome no ONNX) no expoente que o .espdl grava para o tensor chave."""
        if not qdq or not exps.get(chave):
            return t
        e = exps[chave][0]
        s, z = nome("s"), nome("z")
        ini.append(numpy_helper.from_array(np.array(2.0 ** e, np.float32), s))
        ini.append(numpy_helper.from_array(np.array(0, np.int8), z))
        q, d = nome(t + "_q"), nome(t + "_dq")
        nodes.append(helper.make_node("QuantizeLinear", [t, s, z], [q]))
        nodes.append(helper.make_node("DequantizeLinear", [q, s, z], [d]))
        return d

    atual = {ent[0]: requant(ent[0], ent[0])}
    for n in nos:
        op, a = n["op"], n["attr"]
        x = [atual.get(i, i) for i in n["ent"]]
        y = nome(n["sai"][0] + "_raw")
        if op == "Conv":
            g = a["group"]
            w = filtro_oihw(torch.from_numpy(p[n["ent"][1]]), g).numpy()
            wn = nome("w")
            ini.append(numpy_helper.from_array(w, wn))
            entradas = [x[0], wn]
            if len(n["ent"]) > 2:
                bn = nome("b")
                ini.append(numpy_helper.from_array(p[n["ent"][2]], bn))
                entradas.append(bn)
            pads = a["pads"]  # ONNX: [topo, esq, baixo, dir]
            nodes.append(helper.make_node("Conv", entradas, [y], group=g, kernel_shape=a["kernel_shape"],
                                          strides=a["strides"], pads=pads, dilations=a["dilations"]))
            if a.get("activation") == "Relu":
                y2 = nome("relu")
                nodes.append(helper.make_node("Relu", [y], [y2]))
                y = y2
        elif op == "PRelu":
            sn = nome("alpha")
            ini.append(numpy_helper.from_array(p[n["ent"][1]].reshape(-1, 1, 1), sn))
            nodes.append(helper.make_node("PRelu", [x[0], sn], [y]))
        elif op == "Add":
            nodes.append(helper.make_node("Add", x, [y]))
        elif op == "Concat":
            nodes.append(helper.make_node("Concat", x, [y], axis={3: 1, -1: 1}.get(a["axis"], a["axis"])))
        else:
            raise NotImplementedError(op)
        atual[n["sai"][0]] = requant(y, n["sai"][0])
    saidas = []
    for s_ in sai:
        nodes.append(helper.make_node("Identity", [atual[s_]], [s_]))
        saidas.append(helper.make_tensor_value_info(s_, TensorProto.FLOAT, ["N", f"C_{s_}", f"H_{s_}", f"W_{s_}"]))
    entrada = helper.make_tensor_value_info(ent[0], TensorProto.FLOAT, forma_entrada or ["N", 3, "H", "W"])
    m = helper.make_model(helper.make_graph(nodes, Path(caminho).stem, [entrada], saidas, ini),
                          opset_imports=[helper.make_opsetid("", 19)])
    m.ir_version = 9
    onnx.checker.check_model(m)
    return m, exps, ent, sai


class ModeloOnnx:
    def __init__(self, caminho, qdq=False, threads=0):
        m, self.exps, self.ent, self.sai = exportar(caminho, qdq)
        so = ort.SessionOptions()
        if threads:
            so.intra_op_num_threads = threads
        self.sess = ort.InferenceSession(m.SerializeToString(), so, providers=["CPUExecutionProvider"])

    def expoente(self, nome):
        return self.exps[nome][0]

    def saidas(self, x):
        """x: tensor NHWC (como o ModeloEsp); devolve {saída: tensor NHWC}."""
        xn = np.ascontiguousarray(x.numpy().transpose(0, 3, 1, 2))
        r = self.sess.run(self.sai, {self.ent[0]: xn})
        return {k: torch.from_numpy(v.transpose(0, 2, 3, 1).copy()) for k, v in zip(self.sai, r)}


class MFNOnnx(ModeloOnnx):
    def __call__(self, x):
        return self.saidas(x)[self.sai[0]].reshape(x.shape[0], -1)
