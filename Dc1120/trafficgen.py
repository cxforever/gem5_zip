# zipobject_tg_inst.py
import m5
from m5.objects import *
import os

# ------------------------------------------------------------
# 1. 系统与总线
# ------------------------------------------------------------
system = System()
system.clk_domain = SrcClockDomain(clock='1GHz',
                                   voltage_domain=VoltageDomain())
system.mem_mode = "timing"
system.mem_ranges = [
    AddrRange('1GiB')
    ]

system.membus = SystemXBar()


# ------------------------------------------------------------
# 2. 内存控制器
# ------------------------------------------------------------
system.mem_ctrl = MemCtrl()
system.mem_ctrl.dram = DDR3_1600_8x8(range=system.mem_ranges[0])
system.mem_ctrl.port = system.membus.mem_side_ports
system.system_port = system.membus.cpu_side_ports

# ------------------------------------------------------------
# 3. ZipObject 实例化（MMIO 地址放在高区）
# ------------------------------------------------------------
A_ADDR  = 0x0
B_ADDR  = 0x0
RES_ADDR = 0x10000000


system.zipobj = ZipObject(
    input_buffer_entries=16,
    output_buffer_entries=16,
    input_latency=2,
    output_latency=2,
    response_latency=2,
    addr_a_start=A_ADDR, addr_a_size="4KiB",
    addr_b_start=B_ADDR, addr_b_size="4KiB",
    result_addr=RES_ADDR,
    data_unit_size="8B",

)
system.dc = DataController(
input_buffer_entries = 32,
output_buffer_entries_a = 32,
output_buffer_entries_b = 32,
input_latency = 1,
output_latency = 1,
packet_data_size = "8B",
addr_range = AddrRange(0x0, size=0x10000),

)
# ZipObject 端口连接（Slave→mem_side, Master→cpu_side）
# system.zipobj.input_port_a = system.membus.mem_side_ports
# system.zipobj.input_port_b = system.membus.mem_side_ports
system.zipobj.output_port  = system.membus.cpu_side_ports

# ------------------------------------------------------------
# 4. 两个 TrafficGen：TG_A & TG_B
# ------------------------------------------------------------
# 创建配置文件路径
thisdir = os.path.dirname(os.path.realpath(__file__))
tg_a_cfg = os.path.join(thisdir, "tg_a.cfg")

cfg_legacy = """\
STATE 0 10000000 LINEAR 0 0 4096 8 1000 1000 0
STATE 1 10000000 IDLE
INIT 0
TRANSITION 0 1 1
TRANSITION 1 0 1
"""

# cfg_legacy = """\
# STATE 0 10000000 LINEAR 0x21000000 8 4096 8 1000 1000 0
# STATE 1 10000000 IDLE
# INIT 0
# TRANSITION 0 1 1
# TRANSITION 1 0 1
# """

with open(tg_a_cfg, "w") as f:
    f.write(cfg_legacy)

# 两个流量发生器
system.tg_a = TrafficGen(config_file=tg_a_cfg)


# 连接端口：TrafficGen 是 Master -> membus.cpu_side_ports
system.tg_a.port = system.dc.input_port
system.dc.output_port_a = system.zipobj.input_port_a
system.dc.output_port_b = system.zipobj.input_port_b
# ------------------------------------------------------------
# 5. Root & Simulation
# ------------------------------------------------------------
root = Root(full_system=False, system=system)
m5.instantiate()

print("==== Begin simulation with two TrafficGens driving ZipObject ====")
exit_event = m5.simulate(200_000_000)
print(f"Exiting @ tick {m5.curTick()} because {exit_event.getCause()}")
