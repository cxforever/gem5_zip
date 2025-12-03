# Etoobj.py
from m5.params import *
from m5.objects import ClockedObject

class EtoObj(ClockedObject):
    type = 'EtoObj'
    cxx_header = "zip_jianmo/etoobj/etoobj.hh"
    cxx_class = 'gem5::EtoObj'

    # 清晰的端口命名
    multi_in_ports = VectorResponsePort("Multiple input ports (from simobjects)")
    single_out_port = RequestPort("Single output port (to membus)")

    # 可配置的参数
    num_inputs = Param.Unsigned(8, "Number of input ports")
    input_latencies = VectorParam.Cycles([1, 1, 1, 1, 1, 1, 1, 1],
        "Per-input processing latencies (cycles)")
    output_latency = Param.Cycles(2, "Output transmission latency (cycles)")

    addr_range = Param.AddrRange(AddrRange(0x20000000, size=0x100000),
                                 "Address range serviced by the input ports")