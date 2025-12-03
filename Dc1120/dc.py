# configs/zip_jianmo/zip/zip.py
import m5
from m5.objects import *
from m5.util import addToPath
import os

# 添加gem5路径
addToPath('../../')

# 创建系统
system = System()

# 设置时钟和电压域
system.clk_domain = SrcClockDomain()
system.clk_domain.clock = '1GHz'
system.clk_domain.voltage_domain = VoltageDomain()

A_ADDR = 0x21000000
B_ADDR = 0x21000000
RES_ADDR = 0x10000000
DC_ADDR = 0x21000000
# 设置内存模式
system.mem_mode = 'timing'
# 内存范围定义 - 确保不重叠
# 当前代码（有语法错误）
system.mem_ranges = [
    AddrRange(start=0x00000000, size='512MB'),      # 索引 0
    AddrRange(DC_ADDR, DC_ADDR + 0xFFF),           # 缺少逗号
    AddrRange(A_ADDR, A_ADDR + 0xFFF),     # ZipObject 端口A
    AddrRange(B_ADDR, B_ADDR + 0xFFF),     # ZipObject 端口B
    AddrRange(RES_ADDR, RES_ADDR + 0xFFF)  # 结果区域
]


# 创建CPU
system.cpu = X86TimingSimpleCPU()

# 创建内存总线
system.membus = SystemXBar()

# 创建第一个内存控制器 - 连接到总线（用于CPU访问）
system.mem_ctrl_bus = MemCtrl()
system.mem_ctrl_bus.dram = DDR3_1600_8x8()
system.mem_ctrl_bus.dram.range = system.mem_ranges[0]  # CPU内存范围

# # 创建第二个内存控制器 - 直接连接到ZipObject输出端口（用于DMA）
# system.mem_ctrl_dma = MemCtrl()
# system.mem_ctrl_dma.dram = DDR3_1600_8x8()
# system.mem_ctrl_dma.dram.range = system.mem_ranges[1]  # DMA内存范围
# 中断控制器连接
system.cpu.createInterruptController()
system.cpu.interrupts[0].pio = system.membus.mem_side_ports
system.cpu.interrupts[0].int_requestor = system.membus.cpu_side_ports
system.cpu.interrupts[0].int_responder = system.membus.mem_side_ports


system.zipobj = ZipObject(
    input_buffer_entries=64,
    output_buffer_entries=64,
    input_latency=2,
    output_latency=2,
    response_latency=2,
    addr_a_start=A_ADDR, addr_a_size="4KiB",
    addr_b_start=B_ADDR, addr_b_size="4KiB",
    result_addr=RES_ADDR,
    data_unit_size="16B",

)
system.dc = DataController(
input_buffer_entries = 64,
output_buffer_entries_a = 64,
output_buffer_entries_b = 64,
input_latency = 1,
output_latency = 1,
packet_data_size = "16B",
addr_range = AddrRange(0x21000000, size=0x1000000),

)

# === 连接方式 ===
# CPU缓存连接到内存总线
system.memobj = SimpleMemobj()

# Hook the CPU ports up to the cache
system.cpu.icache_port = system.memobj.inst_port
system.cpu.dcache_port = system.memobj.data_port
system.memobj.mem_side = system.membus.cpu_side_ports
# 第一个内存控制器连接到总线
system.mem_ctrl_bus.port = system.membus.mem_side_ports

# ZipObject输入端口连接到总线（接收CPU配置）
system.dc.input_port = system.membus.mem_side_ports

system.dc.output_port_a = system.zipobj.input_port_a
system.dc.output_port_b = system.zipobj.input_port_b

# ZipObject输出端口直接连接到第二个内存控制器（DMA专用）
# system.zipobj.output_port = system.mem_ctrl_dma.port
system.zipobj.output_port = system.membus.cpu_side_ports
# 系统端口
system.system_port = system.membus.cpu_side_ports

# 创建测试程序
process = Process()
# Set the command
# grab the specific path to the binary
thispath = os.path.dirname(os.path.realpath(__file__))
binpath = os.path.join(
    thispath, "dc"
)
# cmd is a list which begins with the executable (like argv)
process.cmd = [binpath]
# Set the cpu to use the process as its workload and create thread contexts
system.cpu.workload = process
system.cpu.createThreads()

system.workload = SEWorkload.init_compatible(binpath)

# set up the root SimObject and start the simulation
root = Root(full_system=False, system=system)
m5.instantiate()

# === 内存映射 ===
print("=== ZipObject Address Mapping ===")
process.map(0x21000000, 0x21000000, 0x100000, cacheable=False)



print("运行模拟...")
exit_event = m5.simulate(100_000_000_000_000)

print(f"模拟结束: {exit_event.getCause()}")
print("=== ZipObject 验证测试完成 ===")