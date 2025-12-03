#include "zip_jianmo/Dc/data_controller.hh"

#include "base/logging.hh"
#include "debug/DataController.hh"
#include "mem/packet.hh"
#include "mem/packet_access.hh"
#include "mem/request.hh"

#include <cstring>
#include <algorithm>

namespace gem5
{

/* ==================== InputPort 响应事件处理 ==================== */

void
DataController::InputPort::processSendRespEvent()
{
    if (pendingResponses.empty()) return;

    PacketPtr pkt = pendingResponses.front();
    pendingResponses.pop_front();

    DPRINTF(DataController, "%s: Firing scheduled response: %s\n",
            name().c_str(), pkt->print().c_str());

    if (!sendTimingResp(pkt)) {
        // 如果发送仍然失败，放回队列并重新调度
        pendingResponses.push_front(pkt);
        owner->schedule(sendRespEvent, owner->clockEdge(Cycles(1)));
        DPRINTF(DataController, "%s: Response send failed, rescheduling\n",
                name().c_str());
    }
    // 注意：成功发送后不要删除 pkt，gem5 会负责清理

    if (!pendingResponses.empty()) {
        owner->schedule(sendRespEvent, owner->clockEdge(Cycles(1)));
    }
}

DataController::InputPort::InputPort(DataController* owner, const std::string& name)
    : ResponsePort(name), owner(owner),
      sendRespEvent([this]{ processSendRespEvent(); }, name + ".sendRespEvent")
{
}

/* ==================== 辅助函数 ==================== */

PacketPtr
DataController::createPacketCopy(PacketPtr src)
{
    const size_t size = src->getSize();
    RequestPtr req = std::make_shared<Request>(
        src->getAddr(), size, 0, 0);

    PacketPtr pkt = new Packet(req, src->cmd);

    pkt->dataDynamic(new uint8_t[size]);
    const uint8_t *srcptr = src->getConstPtr<uint8_t>();
    if (srcptr && size > 0)
        std::memcpy(pkt->getPtr<uint8_t>(), srcptr, size);

    return pkt;
}

void
DataController::safeDeletePacket(PacketPtr pkt)
{
    if (pkt) {
        pkt->deleteData();
        delete pkt;
    }
}

/* ==================== InputPort 实现（CPU -> DC） ==================== */

bool
DataController::InputPort::recvTimingReq(PacketPtr pkt)
{
    DPRINTF(DataController, "%s: recvTimingReq: %s (size=%u addr=%#llx)\n",
            name().c_str(), pkt->print().c_str(), pkt->getSize(), pkt->getAddr());

    needToSendRetry = false;

    // 地址范围检查
    if (!owner->addrRange.contains(pkt->getAddr())) {
        DPRINTF(DataController, "%s: Address %#llx not in our range [%#llx:%#llx]\n",
                name().c_str(), pkt->getAddr(),
                owner->addrRange.start(), owner->addrRange.end());
        return false;
    }

    // 输入缓冲满：要求上游重试
    if (owner->inputBuffer.full()) {
        DPRINTF(DataController, "%s: input buffer full (%zu/%zu), need retry\n",
                name().c_str(), owner->inputBuffer.size(), owner->inputBuffer.capacity());
        needToSendRetry = true;
        return false;
    }

    // === 重要修复：正确处理数据包生命周期 ===
    // 复制数据到 TaskItem
    TaskItem item;
    item.addr = pkt->getAddr();
    item.data.resize(pkt->getSize());
    if (pkt->getSize() > 0) {
        std::memcpy(item.data.data(), pkt->getConstPtr<uint8_t>(), pkt->getSize());
    }

    Tick ready = owner->clockEdge(owner->inputLatency);
    bool success = owner->inputBuffer.push(item, ready);

    if (!success) {
        DPRINTF(DataController, "%s: failed to push TaskItem into input buffer\n",
                name().c_str());
        needToSendRetry = true;
        return false;
    }

    DPRINTF(DataController,
            "%s: enqueued TaskItem, ready at %llu, inputBuffer size=%zu/%zu\n",
            name().c_str(), (unsigned long long)ready,
            owner->inputBuffer.size(), owner->inputBuffer.capacity());

    owner->scheduleNextInputEvent(ready);

    // === 修复：使用原始数据包发送响应（不要删除原始包） ===
    if (pkt->needsResponse()) {
        // 将原始数据包转换为响应
        pkt->makeResponse();
        DPRINTF(DataController, "%s: Converted to response: %s\n",
                name().c_str(), pkt->print().c_str());
        
        // 将响应包加入队列异步发送
        pendingResponses.push_back(pkt);
        if (!sendRespEvent.scheduled()) {
            owner->schedule(sendRespEvent, owner->clockEdge(Cycles(1)));
        }
    } else {
        // 如果不需要响应，直接删除数据包
        delete pkt;
    }

    return true;
}

Tick
DataController::InputPort::recvAtomic(PacketPtr pkt)
{
    DPRINTF(DataController, "%s: recvAtomic: %s (data size: %u bytes)\n",
            name().c_str(), pkt->print().c_str(), pkt->getSize());

    // 原子模式：直接复制并发到 A/B
    PacketPtr pktA = owner->createPacketCopy(pkt);
    PacketPtr pktB = owner->createPacketCopy(pkt);

    Tick latA = owner->outputPortA.sendAtomic(pktA);
    Tick latB = owner->outputPortB.sendAtomic(pktB);

    owner->safeDeletePacket(pktA);
    owner->safeDeletePacket(pktB);

    return owner->clockPeriod() + std::max(latA, latB);
}

void
DataController::InputPort::recvFunctional(PacketPtr pkt)
{
    DPRINTF(DataController, "%s: recvFunctional: %s (data size: %u bytes)\n",
            name().c_str(), pkt->print().c_str(), pkt->getSize());

    PacketPtr pktA = owner->createPacketCopy(pkt);
    PacketPtr pktB = owner->createPacketCopy(pkt);

    owner->outputPortA.sendFunctional(pktA);
    owner->outputPortB.sendFunctional(pktB);

    owner->safeDeletePacket(pktA);
    owner->safeDeletePacket(pktB);
}

void
DataController::InputPort::recvRespRetry()
{
    DPRINTF(DataController, "%s: recvRespRetry\n", name().c_str());
    
    if (blockedPacket) {
        PacketPtr pkt = blockedPacket;
        blockedPacket = nullptr;
        sendTimingResp(pkt);
    }
}

AddrRangeList
DataController::InputPort::getAddrRanges() const
{
    AddrRangeList ranges;
    ranges.push_back(owner->addrRange);
    return ranges;
}

/* ==================== OutputPort 实现（DC -> Zip） ==================== */

void
DataController::OutputPort::sendPacket(PacketPtr pkt)
{
    panic_if(blocked(), "Should not call sendPacket while blocked!");

    DPRINTF(DataController, "%s: forwarding pkt: %s\n",
            name().c_str(), pkt->print().c_str());

    if (!sendTimingReq(pkt)) {
        DPRINTF(DataController, "%s: downstream busy, blocking packet\n",
                name().c_str());
        blockedPacket = pkt;
        needToSendRetry = true;
    }
    // 如果成功发送，则接收方负责 delete pkt。
}

bool
DataController::OutputPort::recvTimingResp(PacketPtr pkt)
{
    DPRINTF(DataController, "%s: recvTimingResp: %s (dropping response)\n",
            name().c_str(), pkt->print().c_str());
    owner->safeDeletePacket(pkt);
    return true;
}

void
DataController::OutputPort::recvReqRetry()
{
    if (!blocked()) return;

    PacketPtr pkt = blockedPacket;
    blockedPacket = nullptr;
    needToSendRetry = false;

    DPRINTF(DataController, "%s: recvReqRetry, retrying blocked packet\n",
            name().c_str());

    if (!sendTimingReq(pkt)) {
        DPRINTF(DataController, "%s: still blocked after retry\n",
                name().c_str());
        blockedPacket = pkt;
        needToSendRetry = true;
    }
}

/* ==================== 构造与初始化 ==================== */

DataController::DataController(const DataControllerParams &p)
    : ClockedObject(p),
      inputPort(this, name() + ".input_port"),
      outputPortA(this, name() + ".output_port_a"),
      outputPortB(this, name() + ".output_port_b"),
      nextInputEvent([this]{ processNextInputEvent(); }, name() + ".inputEvent"),
      nextOutputEvent([this]{ processNextOutputEvent(); }, name() + ".outputEvent"),
      nextRetryEvent([this]{ processNextRetryEvent(); }, name() + ".retryEvent"),
      inputBuffer(p.input_buffer_entries),
      outputBufferA(p.output_buffer_entries_a),
      outputBufferB(p.output_buffer_entries_b),
      inputLatency(p.input_latency),
      outputLatency(p.output_latency),
      addrRange(p.addr_range),
      packetDataSize(p.packet_data_size)
{
    DPRINTF(DataController,
            "Constructed DataController: inputLat=%d outputLat=%d "
            "packetDataSize=%llu bytes\n"
            "Input buffer: %zu entries, Output buffer A: %zu entries, "
            "Output buffer B: %zu entries\n",
            inputLatency, outputLatency,
            static_cast<unsigned long long>(packetDataSize),
            inputBuffer.capacity(), outputBufferA.capacity(),
            outputBufferB.capacity());
}

void
DataController::init()
{
    ClockedObject::init();
    inputPort.sendRangeChange();
    DPRINTF(DataController,
            "DataController initialized, addrRange [%#llx - %#llx]\n",
            static_cast<unsigned long long>(addrRange.start()),
            static_cast<unsigned long long>(addrRange.end()));
}

Port &
DataController::getPort(const std::string &if_name, PortID idx)
{
    if (if_name == "input_port")
        return inputPort;
    else if (if_name == "output_port_a")
        return outputPortA;
    else if (if_name == "output_port_b")
        return outputPortB;
    else
        return ClockedObject::getPort(if_name, idx);
}

/* ==================== 事件调度 ==================== */

void
DataController::scheduleNextInputEvent(Tick when)
{
    if (inputBuffer.empty()) return;

    Tick when_actual = when;
    if (when_actual < curTick())
        when_actual = curTick();

    if (!nextInputEvent.scheduled()) {
        schedule(nextInputEvent, when_actual);
        DPRINTF(DataController, "Scheduled nextInputEvent at %llu\n",
                (unsigned long long)when_actual);
    }
}

void
DataController::scheduleNextOutputEvent(Tick when)
{
    if (outputBufferA.empty() || outputBufferB.empty()) {
        DPRINTF(DataController,
                "scheduleNextOutputEvent: buffers not both ready (A:%zu, B:%zu), skipping\n",
                outputBufferA.size(), outputBufferB.size());
        return;
    }

    Tick readyA = outputBufferA.firstReadyTime();
    Tick readyB = outputBufferB.firstReadyTime();
    Tick when_actual = std::max(readyA, readyB);

    if (when_actual <= curTick()) {
        Tick old_when = when_actual;
        when_actual = clockEdge(Cycles(1));
        DPRINTF(DataController,
                "scheduleNextOutputEvent: adjusted from %llu to %llu (curTick=%llu)\n",
                (unsigned long long)old_when,
                (unsigned long long)when_actual,
                (unsigned long long)curTick());
    }

    DPRINTF(DataController,
            "scheduleNextOutputEvent: when=%llu, actual=%llu, curTick=%llu\n",
            when, when_actual, (unsigned long long)curTick());

    if (nextOutputEvent.scheduled()) {
        deschedule(nextOutputEvent);
        DPRINTF(DataController, "Descheduled existing nextOutputEvent\n");
    }

    schedule(nextOutputEvent, when_actual);
    DPRINTF(DataController, "Scheduled nextOutputEvent at %llu\n",
            (unsigned long long)when_actual);
}

void
DataController::scheduleNextRetryEvent(Tick when)
{
    if ((inputPort.needRetry() || outputPortA.needRetry() || outputPortB.needRetry()) &&
        !nextRetryEvent.scheduled()) {
        schedule(nextRetryEvent, when);
        DPRINTF(DataController, "Scheduled nextRetryEvent at %llu\n",
                (unsigned long long)when);
    }
}

/* ==================== 事件处理 ==================== */

void
DataController::processNextInputEvent()
{
    DPRINTF(DataController, "processNextInputEvent at tick %llu\n", curTick());

    if (inputBuffer.empty() || !inputBuffer.hasReady(curTick()))
        return;

    if (outputBufferA.full() || outputBufferB.full()) {
        DPRINTF(DataController,
                "Output buffers full (A:%zu/%zu, B:%zu/%zu), rescheduling\n",
                outputBufferA.size(), outputBufferA.capacity(),
                outputBufferB.size(), outputBufferB.capacity());
        scheduleNextInputEvent(nextCycle());
        return;
    }

    // 从输入缓冲取出 TaskItem（Zip 风格）
    TaskItem item = inputBuffer.front();
    inputBuffer.pop();

    DPRINTF(DataController,
            "Processing TaskItem: addr=%#llx size=%zu\n",
            (unsigned long long)item.addr, item.data.size());

    Tick ready = clockEdge(outputLatency);

    // 根据 TaskItem 创建两个 WriteReq 发往 ZipObject
    RequestPtr reqA = std::make_shared<Request>(item.addr, item.data.size(), 0, 0);
    RequestPtr reqB = std::make_shared<Request>(item.addr, item.data.size(), 0, 0);

    PacketPtr pktA = new Packet(reqA, MemCmd::WriteReq);
    PacketPtr pktB = new Packet(reqB, MemCmd::WriteReq);

    if (!item.data.empty()) {
        pktA->dataDynamic(new uint8_t[item.data.size()]);
        pktB->dataDynamic(new uint8_t[item.data.size()]);
        std::memcpy(pktA->getPtr<uint8_t>(), item.data.data(), item.data.size());
        std::memcpy(pktB->getPtr<uint8_t>(), item.data.data(), item.data.size());
    }

    bool successA = outputBufferA.push(pktA, ready);
    bool successB = outputBufferB.push(pktB, ready);

    if (!successA || !successB) {
        DPRINTF(DataController,
                "Output buffer push failed (A:%s, B:%s), dropping TaskItem\n",
                successA ? "success" : "failed",
                successB ? "success" : "failed");
        if (!successA) safeDeletePacket(pktA);
        if (!successB) safeDeletePacket(pktB);
        scheduleNextInputEvent(nextCycle());
        return;
    }

    DPRINTF(DataController,
            "Pushed to output buffers (A:%zu/%zu, B:%zu/%zu), ready at %llu\n",
            outputBufferA.size(), outputBufferA.capacity(),
            outputBufferB.size(), outputBufferB.capacity(),
            (unsigned long long)ready);

    scheduleNextOutputEvent(ready);

    if (!inputBuffer.empty())
        scheduleNextInputEvent(inputBuffer.firstReadyTime());

    scheduleNextRetryEvent(nextCycle());
}

void
DataController::processNextOutputEvent()
{
    DPRINTF(DataController, "=== ENTER processNextOutputEvent at %llu ===\n", curTick());
    DPRINTF(DataController,
            "Output buffers: A(size=%zu, ready=%llu), B(size=%zu, ready=%llu)\n",
            outputBufferA.size(),
            outputBufferA.empty() ? 0 : outputBufferA.firstReadyTime(),
            outputBufferB.size(),
            outputBufferB.empty() ? 0 : outputBufferB.firstReadyTime());
    DPRINTF(DataController,
            "Output ports blocked: A=%d, B=%d\n",
            outputPortA.blocked(), outputPortB.blocked());

    if (outputBufferA.empty() || outputBufferB.empty()) {
        DPRINTF(DataController,
                "Output buffers not both ready (A:%zu, B:%zu), rescheduling\n",
                outputBufferA.size(), outputBufferB.size());
        scheduleNextOutputEvent(nextCycle());
        return;
    }

    if (!outputBufferA.hasReady(curTick()) ||
        !outputBufferB.hasReady(curTick())) {
        DPRINTF(DataController,
                "Output buffers not ready at current tick, rescheduling\n");
        scheduleNextOutputEvent(nextCycle());
        return;
    }

    if (outputPortA.blocked() || outputPortB.blocked()) {
        DPRINTF(DataController,
                "Output ports blocked, rescheduling to next cycle\n");
        scheduleNextOutputEvent(nextCycle());
        return;
    }

    PacketPtr pktA = outputBufferA.front();
    PacketPtr pktB = outputBufferB.front();
    outputBufferA.pop();
    outputBufferB.pop();

    DPRINTF(DataController,
            "Sending packets to both output ports (A:%zu/%zu, B:%zu/%zu)\n",
            outputBufferA.size(), outputBufferA.capacity(),
            outputBufferB.size(), outputBufferB.capacity());

    outputPortA.sendPacket(pktA);
    outputPortB.sendPacket(pktB);

    if (!outputBufferA.empty() && !outputBufferB.empty()) {
        scheduleNextOutputEvent(
            std::max(outputBufferA.firstReadyTime(),
                     outputBufferB.firstReadyTime()));
    }

    if (!inputBuffer.empty())
        scheduleNextInputEvent(inputBuffer.firstReadyTime());

    scheduleNextRetryEvent(nextCycle());
}

void
DataController::processNextRetryEvent()
{
    DPRINTF(DataController, "processNextRetryEvent at tick %llu\n", curTick());

    if (inputPort.needRetry()) {
        DPRINTF(DataController, "Sending retry to input port\n");
        inputPort.clearRetry();
        inputPort.sendRetryReq();
    }

    if (outputPortA.needRetry()) {
        DPRINTF(DataController, "Sending retry to output port A\n");
        outputPortA.clearRetry();
        outputPortA.sendRetryResp();
    }
    if (outputPortB.needRetry()) {
        DPRINTF(DataController, "Sending retry to output port B\n");
        outputPortB.clearRetry();
        outputPortB.sendRetryResp();
    }
}

} // namespace gem5