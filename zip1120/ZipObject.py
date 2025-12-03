# ZipObject.py
from m5.params import *
from m5.proxy import *

from m5.objects.ClockedObject import ClockedObject

class ZipObject(ClockedObject):
    type = 'ZipObject'
    cxx_header = "zip_jianmo/Zip_object/zip_object.hh"
    cxx_class  = "gem5::ZipObject"

    system = Param.System(Parent.any, "System this object belongs to")

    # 两个从端口 + 一个主端口
    input_port_a = ResponsePort("Monitor port A")
    input_port_b = ResponsePort("Task port B")
    output_port  = RequestPort("DMA write port")

    # MMIO 地址区间
    addr_a_start = Param.Addr(0x41000000, "Start address for input port A")
    addr_a_size  = Param.Addr(0x1000,     "Size for input port A region")
    addr_b_start = Param.Addr(0x42000000, "Start address for input port B")
    addr_b_size  = Param.Addr(0x1000,     "Size for input port B region")

    # 缓冲与延迟
    input_buffer_entries  = Param.Int(16, "Entries of input task buffer")
    output_buffer_entries = Param.Int(16, "Entries of output buffer")
    response_buffer_entries = Param.Int(8, "Unused (reserved)")

    input_latency    = Param.Cycles(2, "Input latency cycles")
    output_latency   = Param.Cycles(3, "Output latency cycles")
    response_latency = Param.Cycles(2, "Response latency cycles (reserved)")

    # 修复这里：默认值必须是字符串，不能是整数
    data_unit_size = Param.MemorySize("4B", "Data unit size for read/write packets")
    
    # 结果写回的 DRAM 物理地址基址（必须位于 DRAM 范围内）
    result_addr = Param.Addr(0x80000000,"Base DRAM address for DMA result writes")