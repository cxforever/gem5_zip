#include "zip_jianmo/etoobj/etoobj.hh"
#include "debug/EtoObj.hh"
#include "base/trace.hh"

namespace gem5
{

EtoObj::EtoObj(const EtoObjParams &p)
    : ClockedObject(p),
      single_out_port(this, name() + ".single_out_port"),
      numInputs(p.num_inputs),
      outputLatency(p.output_latency),
      addrRange(p.addr_range),
      outQueue(p.output_latency),
      nextInputPort(0),
      outputBlocked(false),
      outputEvent([this]{ processOutputEvent(); }, name() + ".outputEvent")
{
    // 转换 Cycles 到 Tick
    unsigned latCount = p.input_latencies.size();
    inputLatencies.reserve(numInputs);
    
    for (unsigned i = 0; i < numInputs; ++i) {
        // 将 Cycles 转换为 Tick
        Cycles cycles = (i < latCount) ? p.input_latencies[i] : p.input_latencies.back();
        inputLatencies.push_back(cycles * clockPeriod());
    }

    inQueues.reserve(numInputs);
    inputEvents.reserve(numInputs);

    // 创建多个输入端口
    for (unsigned i = 0; i < numInputs; ++i) {
        multi_in_ports.emplace_back(
            std::make_unique<MultiInPort>(this, csprintf("%s.multi_in_ports[%d]", name(), i), i));

        // 使用转换后的 Tick 延迟
        inQueues.emplace_back(TimedQueue<PacketPtr>(inputLatencies[i]));
        
        // 创建输入处理事件
        inputEvents.emplace_back(EventFunctionWrapper(
            [this, i]{ processInputEvent(i); }, csprintf("%s.inputEvent[%d]", name(), i)));
    }

    DPRINTF(EtoObj, "Initialized EtoObj with %u input ports, output latency %llu\n", 
            numInputs, outputLatency);
}

/*------------------ 端口访问 ------------------*/
Port &
EtoObj::getPort(const std::string &if_name, PortID idx)
{
    if (if_name == "multi_in_ports") {
        if (idx >= multi_in_ports.size()) {
            panic("EtoObj: Invalid multi_in_ports index %d", idx);
        }
        return *multi_in_ports.at(idx);
    }
    if (if_name == "single_out_port") {
        return single_out_port;
    }
    return ClockedObject::getPort(if_name, idx);
}

/*------------------ MultiInPort ------------------*/
void EtoObj::MultiInPort::sendPacket(PacketPtr pkt)
{
    if (!sendTimingResp(pkt)) {
        blockedPacket = pkt;
        DPRINTF(EtoObj, "Input port %u blocked, storing packet: %s\n", 
                id, pkt->print().c_str());
    } else {
        DPRINTF(EtoObj, "Input port %u sent response: %s\n", 
                id, pkt->print().c_str());
    }
}

AddrRangeList EtoObj::MultiInPort::getAddrRanges() const
{
    AddrRangeList ranges;
    ranges.push_back(owner->addrRange);
    return ranges;
}

bool EtoObj::MultiInPort::recvTimingReq(PacketPtr pkt)
{
    DPRINTF(EtoObj, "Input port %u received timing request: %s\n", 
            id, pkt->print().c_str());
    return owner->recvTimingReq(pkt, id);
}

Tick EtoObj::MultiInPort::recvAtomic(PacketPtr pkt)
{
    DPRINTF(EtoObj, "Input port %u received atomic request: %s\n", 
            id, pkt->print().c_str());
    return owner->recvAtomic(pkt, id);
}

void EtoObj::MultiInPort::recvFunctional(PacketPtr pkt)
{
    DPRINTF(EtoObj, "Input port %u received functional request: %s\n", 
            id, pkt->print().c_str());
    owner->recvFunctional(pkt, id);
}

void EtoObj::MultiInPort::recvRespRetry()
{
    if (blockedPacket) {
        PacketPtr pkt = blockedPacket;
        blockedPacket = nullptr;
        DPRINTF(EtoObj, "Input port %u retry, resending packet: %s\n", 
                id, pkt->print().c_str());
        sendPacket(pkt);
    }
}

/*------------------ SingleOutPort ------------------*/
void EtoObj::SingleOutPort::sendPacket(PacketPtr pkt)
{
    if (!sendTimingReq(pkt)) {
        blockedPacket = pkt;
        owner->outputBlocked = true;
        DPRINTF(EtoObj, "Output port blocked, storing packet: %s\n", pkt->print().c_str());
    } else {
        DPRINTF(EtoObj, "Output port sent packet: %s\n", pkt->print().c_str());
    }
}

bool EtoObj::SingleOutPort::recvTimingResp(PacketPtr pkt)
{
    DPRINTF(EtoObj, "Output port received timing response: %s\n", pkt->print().c_str());
    return owner->recvTimingResp(pkt);
}

void EtoObj::SingleOutPort::recvReqRetry()
{
    if (blockedPacket) {
        PacketPtr pkt = blockedPacket;
        blockedPacket = nullptr;
        owner->outputBlocked = false;
        
        DPRINTF(EtoObj, "Output port retry, resending packet: %s\n", pkt->print().c_str());
        sendPacket(pkt);
        
        // 重新调度输出事件处理
        if (!owner->outQueue.empty()) {
            owner->scheduleOutputEvent(owner->outQueue.firstReadyTime());
        }
    }
}

/*------------------ 数据传输逻辑 ------------------*/
bool EtoObj::recvTimingReq(PacketPtr pkt, unsigned port)
{
    DPRINTF(EtoObj, "Received timing request from port %u: %s\n", port, pkt->print().c_str());
    
    // 检查端口号有效性
    if (port >= numInputs) {
        panic("EtoObj: Invalid input port %u", port);
    }
    
    // 将数据包加入对应输入端口的队列并应用输入延迟
    inQueues[port].push(pkt, curTick());
    
    DPRINTF(EtoObj, "Input port %u queue size: %zu\n", port, inQueues[port].size());
    
    // 如果没有调度输入处理事件，则调度
    if (!inputEvents[port].scheduled()) {
        scheduleInputEvent(port, inQueues[port].firstReadyTime());
    }
    
    return true;
}

void EtoObj::processInputEvent(unsigned idx)
{
    DPRINTF(EtoObj, "Processing input event for port %u at tick %llu\n", idx, curTick());
    
    auto &queue = inQueues[idx];
    
    // 检查是否有就绪的输入数据包
    if (queue.hasReady(curTick())) {
        PacketPtr pkt = queue.front();
        queue.pop();
        
        DPRINTF(EtoObj, "Input port %u packet ready: %s\n", idx, pkt->print().c_str());
        
        // 将数据包加入输出队列
        outQueue.push(pkt, curTick());
        DPRINTF(EtoObj, "Output queue size: %zu\n", outQueue.size());
        
        // 如果输出端口没有阻塞，调度输出事件
        if (!outputBlocked) {
            scheduleOutputEvent(outQueue.firstReadyTime());
        }
    }
    
    // 如果输入队列还有数据，继续调度处理
    if (!queue.empty()) {
        scheduleInputEvent(idx, queue.firstReadyTime());
    }
}

void EtoObj::processOutputEvent()
{
    DPRINTF(EtoObj, "Processing output event at tick %llu\n", curTick());
    
    // 检查输出端口是否阻塞
    if (outputBlocked) {
        DPRINTF(EtoObj, "Output port is blocked, rescheduling\n");
        schedule(outputEvent, clockEdge(Cycles(1)));
        return;
    }

    // 使用轮流策略选择输入端口
    bool packetSent = false;
    unsigned checkedPorts = 0;
    
    while (checkedPorts < numInputs && !packetSent) {
        unsigned currentPort = nextInputPort;
        nextInputPort = (nextInputPort + 1) % numInputs;
        checkedPorts++;
        
        auto &queue = inQueues[currentPort];
        
        // 检查该输入端口的队列是否有就绪的数据包
        if (queue.hasReady(curTick())) {
            PacketPtr pkt = queue.front();
            queue.pop();
            
            DPRINTF(EtoObj, "Sending packet from input port %u: %s\n", 
                    currentPort, pkt->print().c_str());
            
            single_out_port.sendPacket(pkt);
            packetSent = true;
            
            // 更新输出队列状态
            if (!outQueue.empty()) {
                outQueue.pop();
            }
        }
    }

    // 如果还有数据需要发送，继续调度
    if (!outQueue.empty()) {
        if (packetSent) {
            // 如果成功发送了数据包，根据队列就绪时间调度
            scheduleOutputEvent(outQueue.firstReadyTime());
        } else {
            // 如果没有找到就绪的数据包，稍后重试
            DPRINTF(EtoObj, "No ready packets found, rescheduling output event\n");
            schedule(outputEvent, clockEdge(Cycles(1)));
        }
    }
}

void EtoObj::scheduleInputEvent(unsigned idx, Tick when)
{
    Tick scheduled_time = std::max(when, curTick());
    
    if (!inputEvents[idx].scheduled()) {
        schedule(inputEvents[idx], scheduled_time);
        DPRINTF(EtoObj, "Scheduled input event for port %u at tick %llu\n", idx, scheduled_time);
    } else {
        if (scheduled_time < inputEvents[idx].when()) {
            reschedule(inputEvents[idx], scheduled_time);
            DPRINTF(EtoObj, "Rescheduled input event for port %u to tick %llu\n", idx, scheduled_time);
        }
    }
}

void EtoObj::scheduleOutputEvent(Tick when)
{
    Tick scheduled_time = std::max(when, curTick());
    
    if (!outputEvent.scheduled()) {
        schedule(outputEvent, scheduled_time);
        DPRINTF(EtoObj, "Scheduled output event at tick %llu\n", scheduled_time);
    } else {
        if (scheduled_time < outputEvent.when()) {
            reschedule(outputEvent, scheduled_time);
            DPRINTF(EtoObj, "Rescheduled output event to tick %llu\n", scheduled_time);
        }
    }
}

bool EtoObj::recvTimingResp(PacketPtr pkt)
{
    DPRINTF(EtoObj, "Received timing response: %s\n", pkt->print().c_str());
    
    // 根据轮流策略选择输入端口返回响应
    unsigned targetPort = nextInputPort;
    nextInputPort = (nextInputPort + 1) % numInputs;
    
    DPRINTF(EtoObj, "Routing response to input port %u\n", targetPort);
    multi_in_ports[targetPort]->sendPacket(pkt);
    return true;
}

Tick EtoObj::recvAtomic(PacketPtr pkt, unsigned port)
{
    DPRINTF(EtoObj, "Received atomic request from port %u: %s\n", port, pkt->print().c_str());
    
    // 原子模式下直接通过输出端口发送
    return single_out_port.sendAtomic(pkt);
}

void EtoObj::recvFunctional(PacketPtr pkt, unsigned port)
{
    DPRINTF(EtoObj, "Received functional request from port %u: %s\n", port, pkt->print().c_str());
    
    // 功能模式下直接通过输出端口发送
    single_out_port.sendFunctional(pkt);
}

} // namespace gem5