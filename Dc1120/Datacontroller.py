# DataController.py
from m5.params import *
from m5.proxy import *
from m5.objects.ClockedObject import ClockedObject

class DataController(ClockedObject):
    type = 'DataController'
    cxx_header = "zip_jianmo/Dc/data_controller.hh"
    cxx_class = 'gem5::DataController'

    # -------------------- 端口定义 --------------------
    input_port = ResponsePort("Input port for receiving data")
    output_port_a = RequestPort("Output port A for sending data to target A") 
    output_port_b = RequestPort("Output port B for sending data to target B")

    # -------------------- 参数定义 --------------------
    input_buffer_entries = Param.Unsigned(16, 
        "Number of entries in input buffer")
    output_buffer_entries_a = Param.Unsigned(16, 
        "Number of entries in output buffer A")
    output_buffer_entries_b = Param.Unsigned(16, 
        "Number of entries in output buffer B")

    input_latency = Param.Cycles(1, 
        "Input latency (in cycles)")
    output_latency = Param.Cycles(1, 
        "Output latency (in cycles)")

    packet_data_size = Param.MemorySize("4B", 
        "Size of data payload in each packet")

    addr_range = Param.AddrRange(
        AddrRange(0x21000000, size=0x100000),
        "Address range handled by this DataController"
    )
