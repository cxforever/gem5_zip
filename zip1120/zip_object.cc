#include "zip_jianmo/Zip_object/zip_object.hh"

#include "base/logging.hh"
#include "debug/ZipObject.hh"
#include "mem/packet.hh"
#include "mem/packet_access.hh"
#include "sim/system.hh"

#include <cstring>

namespace gem5 {

/* ==================== InputPort ==================== */

ZipObject::InputPort::InputPort(ZipObject* owner, const std::string& name, const std::string& id)
    : ResponsePort(name), owner(owner), id(id),
      sendRespEvent([this]{ processSendRespEvent(); }, name + ".sendRespEvent")
{
}

void
ZipObject::InputPort::processSendRespEvent()
{
    if (pendingResponses.empty()) return;

    PacketPtr pkt = pendingResponses.front();
    pendingResponses.pop_front();

    DPRINTF(ZipObject, "%s: Firing scheduled response: %s\n",
            name().c_str(), pkt->print().c_str());

    sendPacket(pkt);

    if (!pendingResponses.empty()) {
        owner->schedule(sendRespEvent, owner->clockEdge(owner->responseLatency));
    }
}

bool
ZipObject::InputPort::recvTimingReq(PacketPtr pkt)
{
    DPRINTF(ZipObject, "%s: recvTimingReq: %s\n",
            name().c_str(), pkt->print().c_str());

    needToSendRetry = false;
    bool ok;

    if (id == "A") {
        ok = owner->recvTimingReqA(pkt);
    } else {
        ok = owner->recvTimingReqB(pkt);
    }

    if (!ok) {
        DPRINTF(ZipObject, "%s: Owner rejected request, will retry.\n", name().c_str());
        needToSendRetry = true;
        return false;
    }

    if (pkt->isResponse()) {
        DPRINTF(ZipObject, "%s: Owner processed request, scheduling response: %s\n",
                name().c_str(), pkt->print().c_str());

        pendingResponses.push_back(pkt);
        if (!sendRespEvent.scheduled()) {
            owner->schedule(sendRespEvent, owner->clockEdge(owner->responseLatency));
        }
    } else {
        DPRINTF(ZipObject, "%s: Owner accepted packet, but it's not a response? %s\n",
                name().c_str(), pkt->print().c_str());
    }

    return true;
}

void
ZipObject::InputPort::sendPacket(PacketPtr pkt)
{
    panic_if(blocked(), "Attempted to send while blocked");
    if (!sendTimingResp(pkt)) {
        blockedPacket = pkt;
    }
}

void
ZipObject::InputPort::recvRespRetry()
{
    if (!blocked()) return;
    PacketPtr pkt = blockedPacket;
    blockedPacket = nullptr;
    sendPacket(pkt);
}

AddrRangeList
ZipObject::InputPort::getAddrRanges() const
{
    return (id == "A") ? owner->rangeA : owner->rangeB;
}

Tick
ZipObject::InputPort::recvAtomic(PacketPtr pkt)
{
    DPRINTF(ZipObject, "%s: recvAtomic addr=%#llx\n",
            name().c_str(), pkt->getAddr());
    return owner->recvAtomic(pkt);
}

void
ZipObject::InputPort::recvFunctional(PacketPtr pkt)
{
    DPRINTF(ZipObject, "%s: recvFunctional addr=%#llx\n",
            name().c_str(), pkt->getAddr());
    owner->recvFunctional(pkt);
}

/* ==================== OutputPort ==================== */

bool
ZipObject::OutputPort::recvTimingResp(PacketPtr pkt)
{
    DPRINTF(ZipObject, "%s: recvTimingResp: %s\n", name().c_str(), pkt->print().c_str());
    needToSendRetry = false;
    return owner->recvTimingResp(pkt);
}

void
ZipObject::OutputPort::recvReqRetry()
{   //add
    DPRINTF(ZipObject, "[OutputPort] recvReqRetry, unblocking\n");
    //
    panic_if(!blocked(), "Should never receive retry if not blocked!");
    if (!blocked()) return;
    PacketPtr pkt = blockedPacket;
    blockedPacket = nullptr;
    needToSendRetry = false;
    sendPacket(pkt);
}

// 在 zip_object.cc 的 OutputPort::sendPacket 中修正：
void
ZipObject::OutputPort::sendPacket(PacketPtr pkt)
{
    DPRINTF(ZipObject, "[OutputPort] sendPacket: %s\n", pkt->print().c_str());
    
    if (!sendTimingReq(pkt)) {
        DPRINTF(ZipObject, "[OutputPort] send failed, blocking packet\n");
        blockedPacket = pkt;
        needToSendRetry = true;
    } else {
        DPRINTF(ZipObject, "[OutputPort] send succeeded\n");
    }
}

/* ==================== 构造与初始化 ==================== */

ZipObject::ZipObject(const ZipObjectParams &p)
    : ClockedObject(p),
      inputPortA(this, name() + ".input_port_a", "A"),
      inputPortB(this, name() + ".input_port_b", "B"),
      outputPort(this, name() + ".output_port"),
      inputBufferEntries(p.input_buffer_entries),
      outputBufferEntries(p.output_buffer_entries),
      inputLatency(p.input_latency),
      outputLatency(p.output_latency),
      responseLatency(p.response_latency),
      resultAddr(p.result_addr),
      system(p.system),
      dataUnitSize(p.data_unit_size),
      nextInputEvent([this]{ processNextInputEvent(); }, name() + ".inputEvent"),
      nextOutputEvent([this]{ processNextOutputEvent(); }, name() + ".outputEvent"),
      nextReqRetryEvent([this]{ processNextReqRetryEvent(); }, name() + ".retryEvent")
{
    // 数据单元大小验证
    if (dataUnitSize == 0) {
        warn("ZipObject: data_unit_size is 0, this may cause issues");
    } else if (dataUnitSize > 64 * 1024) {
        warn("ZipObject: data_unit_size %llu is larger than 64KB", 
             static_cast<unsigned long long>(dataUnitSize));
    }
    
    rangeA.push_back(RangeSize(p.addr_a_start, p.addr_a_size));
    rangeB.push_back(RangeSize(p.addr_b_start, p.addr_b_size));
}

bool 
ZipObject::validateDataSize(unsigned size) const
{
    // 允许任意合理的内存大小，最大 64KB
    return size > 0 && size <= 64 * 1024;
}

void
ZipObject::init()
{
    ClockedObject::init();
    dmaRequestorId = system->getRequestorId(this, "zipobj.dma");
    inputPortA.sendRangeChange();
    inputPortB.sendRangeChange();
}

/* ==================== 主体功能 ==================== */

Port&
ZipObject::getPort(const std::string &if_name, PortID idx)
{
    if (if_name == "input_port_a") return inputPortA;
    if (if_name == "input_port_b") return inputPortB;
    if (if_name == "output_port")  return outputPort;
    return ClockedObject::getPort(if_name, idx);
}

Tick
ZipObject::align(Tick when)
{
    if (when <= curTick())
        return clockEdge(Cycles(1));
    Tick delta = when - curTick();
    return clockEdge(Cycles((delta + clockPeriod() - 1) / clockPeriod()));
}

/* ==================== recvTimingReqA/B ==================== */

bool
ZipObject::recvTimingReqA(PacketPtr pkt)
{
    DPRINTF(ZipObject, "[PortA] recvTimingReqA: size=%u addr=%#llx cmd=%s\n",
            pkt->getSize(), pkt->getAddr(), pkt->cmdString().c_str());

    // 忽略不需要响应的维护性数据包
    if (pkt->cmd == MemCmd::WritebackDirty || 
        pkt->cmd == MemCmd::CleanEvict || 
        pkt->cmd == MemCmd::InvalidateReq) {
        DPRINTF(ZipObject, "[PortA] Ignoring maintenance packet: %s\n",
                pkt->cmdString().c_str());
        return true; // 不处理，不响应
    }

    // PortA 只接收数据，不做进一步处理
    if (pkt->isRead()) {
        // 对于读请求，返回0
        uint8_t *data = pkt->getPtr<uint8_t>();
        std::memset(data, 0, pkt->getSize());
        DPRINTF(ZipObject, "[PortA] Read request, returning zeros\n");
    } else if (pkt->isWrite()) {
        // 对于写请求，只记录接收，不存储数据
        DPRINTF(ZipObject, "[PortA] Write request received, data discarded\n");
    }

    // 仅在需要时构造响应
    if (pkt->needsResponse()) {
        pkt->makeResponse();
    }
    
    return true;
}

bool
ZipObject::recvTimingReqB(PacketPtr pkt)
{
    DPRINTF(ZipObject, "[PortB] recvTimingReqB: size=%u addr=%#llx cmd=%s\n",
            pkt->getSize(), pkt->getAddr(), pkt->cmdString().c_str());

    // 忽略维护性数据包
    if (pkt->cmd == MemCmd::WritebackDirty || 
        pkt->cmd == MemCmd::CleanEvict || 
        pkt->cmd == MemCmd::InvalidateReq) {
        DPRINTF(ZipObject, "[PortB] Ignoring maintenance packet: %s\n",
                pkt->cmdString().c_str());
        return true;
    }

    // 对于非写请求，直接返回响应
    if (!pkt->isWrite()) {
        if (pkt->isRead()) {
            uint8_t *data = pkt->getPtr<uint8_t>();
            std::memset(data, 0, pkt->getSize());
            DPRINTF(ZipObject, "[PortB] Read request, returning zeros\n");
        }

        if (pkt->needsResponse()) {
            pkt->makeResponse();
        }
        return true;
    }

    // 检查输入缓冲区是否已满（防止内存溢出）
    if (inputBuffer.size() >= (size_t)inputBufferEntries) {
        DPRINTF(ZipObject, "[PortB] Input buffer full (%u/%u), rejecting request\n",
                static_cast<unsigned int>(inputBuffer.size()), inputBufferEntries);
        return false;
    }

    DPRINTF(ZipObject, "[PortB] Data size: expected=%llu, actual=%u\n", 
            static_cast<unsigned long long>(dataUnitSize), pkt->getSize());

    // 复制数据到动态缓冲区
    std::vector<uint8_t> data(pkt->getSize());
    std::memcpy(data.data(), pkt->getConstPtr<void>(), pkt->getSize());
    
    // 计算偏移量
    Addr offset = pkt->getAddr() - rangeB.front().start();

    DPRINTF(ZipObject, "[PortB] Creating TaskItem: offset=%#llx, data_size=%u\n", 
            offset, pkt->getSize());

    // 计算输入延时后的就绪时间
    Tick ready = clockEdge(inputLatency);
    
    // 创建任务项并推入输入缓冲区
    TaskItem new_item(offset, data.data(), data.size());
    inputBuffer.push(new_item, ready);
    
    DPRINTF(ZipObject, "[PortB] Pushed to inputBuffer, ready at tick %llu, size now: %u\n", 
            ready, static_cast<unsigned int>(inputBuffer.size()));
    
    // 调度输入处理事件
    scheduleNextInputEvent(ready);

    // 构造响应
    if (pkt->needsResponse()) {
        pkt->makeResponse();
    }
    
    return true;
}

/* ==================== 输入事件 ==================== */

void
ZipObject::scheduleNextInputEvent(Tick when)
{
    DPRINTF(ZipObject, "[ScheduleInput] Scheduling event at tick %llu, current=%llu\n", 
            when, curTick());
    
    Tick aligned = align(when);
    DPRINTF(ZipObject, "[ScheduleInput] Aligned to tick %llu\n", aligned);
    
    if (!nextInputEvent.scheduled()) {
        schedule(nextInputEvent, aligned);
        DPRINTF(ZipObject, "[ScheduleInput] Event scheduled successfully\n");
    } else {
        DPRINTF(ZipObject, "[ScheduleInput] Event already scheduled\n");
    }
}

void
ZipObject::processNextInputEvent()
{   
    DPRINTF(ZipObject, "[ProcessInput] EVENT TRIGGERED at tick %llu\n", curTick());
    DPRINTF(ZipObject, "[ProcessInput] inputBuffer: empty=%d, hasReady=%d\n", 
            inputBuffer.empty(), inputBuffer.hasReady(curTick()));
    
    // 检查是否有就绪的任务
    if (inputBuffer.empty() || !inputBuffer.hasReady(curTick())) {
        return;
    }
    
    // 检查输出缓冲区是否已满（防止内存溢出）
    DPRINTF(ZipObject, "[ProcessInput] Processing task, outputBuffer size=%u/%u\n",
            static_cast<unsigned int>(outputBuffer.size()), outputBufferEntries);
            
    if (outputBuffer.size() >= (size_t)outputBufferEntries) {
        DPRINTF(ZipObject, "[ProcessInput] Output buffer full, rescheduling\n");
        schedule(nextInputEvent, clockEdge(Cycles(1)));
        return;
    }

    // 从输入缓冲区取出任务
    TaskItem item = inputBuffer.front();
    inputBuffer.pop();

    // 使用DMA修改目标地址
    Addr dest = resultAddr + item.offset;
    DPRINTF(ZipObject, "[ProcessInput] Creating DMA: offset=%#llx, dest=%#llx, size=%u\n",
            item.offset, dest, static_cast<unsigned int>(item.size()));
    
    // 创建DMA请求包
    RequestPtr req = std::make_shared<Request>(dest, item.size(), 0, dmaRequestorId);
    PacketPtr pkt = new Packet(req, MemCmd::WriteReq);
    uint8_t *buf = new uint8_t[item.size()];
    std::memcpy(buf, item.data.data(), item.size());
    pkt->dataDynamic(buf);
    
    // 计算输出延时后的就绪时间
    Tick ready = clockEdge(outputLatency);
    
    // 推入输出缓冲区
    outputBuffer.push(pkt, ready);
    DPRINTF(ZipObject, "[ProcessInput] DMA packet pushed to outputBuffer, ready at %llu\n", ready);
    
    // 调度输出处理事件
    scheduleNextOutputEvent(ready);
    
    // 检查是否需要重试
    scheduleNextReqRetryEvent(clockEdge(Cycles(1)));
}

/* ==================== 输出事件 ==================== */

void
ZipObject::scheduleNextOutputEvent(Tick when)
{
    Tick t = align(when);
    if (!nextOutputEvent.scheduled()) {
        schedule(nextOutputEvent, t);
        DPRINTF(ZipObject, "[ScheduleOutput] Event scheduled at tick %llu\n", t);
    } else if (t < nextOutputEvent.when()) {
        deschedule(nextOutputEvent);
        schedule(nextOutputEvent, t);
        DPRINTF(ZipObject, "[ScheduleOutput] Event rescheduled to tick %llu\n", t);
    }
}

void
ZipObject::processNextOutputEvent()
{
    //add
    DPRINTF(ZipObject, "=== ENTER ProcessOutput at %llu ===\n", curTick());
    DPRINTF(ZipObject, "OutputBuffer: size=%u, firstReady=%llu, hasReady=%d\n",
            static_cast<unsigned int>(outputBuffer.size()), 
            outputBuffer.empty() ? 0 : outputBuffer.firstReadyTime(),
            outputBuffer.hasReady(curTick()));
    DPRINTF(ZipObject, "OutputPort blocked: %d\n", outputPort.blocked());
    //
    DPRINTF(ZipObject, "[ProcessOutput] EVENT TRIGGERED at tick %llu\n", curTick());
    DPRINTF(ZipObject, "[ProcessOutput] outputBuffer: empty=%d, hasReady=%d\n",
            outputBuffer.empty(), outputBuffer.hasReady(curTick()));
            
    // 检查是否有就绪的数据包
    if (outputBuffer.empty() || !outputBuffer.hasReady(curTick())) {
        return;
    }

    // 检查输出端口是否被阻塞
    if (outputPort.blocked()) {
        DPRINTF(ZipObject, "[ProcessOutput] Output port blocked, rescheduling\n");
        scheduleNextOutputEvent(clockEdge(Cycles(1)));
        return;
    }

    // 从输出缓冲区取出数据包并发送
    PacketPtr pkt = outputBuffer.front();
    outputBuffer.pop();
    
    DPRINTF(ZipObject, "[ProcessOutput] Sending packet: %s\n", pkt->print().c_str());
    outputPort.sendPacket(pkt);

    // 如果输出缓冲区还有数据，继续调度
    if (!outputBuffer.empty()) {
        scheduleNextOutputEvent(outputBuffer.firstReadyTime());
    }
}

/* ==================== 重试事件 ==================== */

void
ZipObject::processNextReqRetryEvent()
{
    DPRINTF(ZipObject, "[RetryEvent] Checking retry needs at tick %llu\n", curTick());
    
    if (inputPortA.needRetry()) {
        DPRINTF(ZipObject, "[RetryEvent] Sending retry to PortA\n");
        inputPortA.clearRetry();
        inputPortA.sendRetryReq();
    }
    if (inputPortB.needRetry()) {
        DPRINTF(ZipObject, "[RetryEvent] Sending retry to PortB\n");
        inputPortB.clearRetry();
        inputPortB.sendRetryReq();
    }
    if (outputPort.needRetry() && !outputBuffer.empty()) {
        DPRINTF(ZipObject, "[RetryEvent] Output port retry available\n");
        outputPort.clearRetry();
        scheduleNextOutputEvent(clockEdge(Cycles(1)));
    }
}

void
ZipObject::scheduleNextReqRetryEvent(Tick when)
{
    if ((inputPortA.needRetry() || inputPortB.needRetry()) && !nextReqRetryEvent.scheduled()) {
        schedule(nextReqRetryEvent, align(when));
        DPRINTF(ZipObject, "[ScheduleRetry] Retry event scheduled\n");
    }
}

/* ==================== 其它接口 ==================== */

void
ZipObject::recvFunctional(PacketPtr pkt)
{
    outputPort.sendFunctional(pkt);
}

Tick
ZipObject::recvAtomic(PacketPtr)
{
    panic("ZipObject::recvAtomic not implemented");
    return 0;
}

// bool
// ZipObject::recvTimingResp(PacketPtr pkt)
// {
//     DPRINTF(ZipObject, "[DMA RESP] %s\n", pkt->print().c_str());
//     // 清理写响应包
//     if (pkt->isWrite()) {
//         delete pkt;
//     }
//     return true;
// }
bool ZipObject::recvTimingResp(PacketPtr pkt)
{
    DPRINTF(ZipObject, "[DMA RESP] %s\n", pkt->print().c_str());
    // 删除所有完成的数据包，不只是写包
    delete pkt;
    return true;
}
} // namespace gem5