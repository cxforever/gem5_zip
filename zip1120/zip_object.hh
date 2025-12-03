#ifndef __ZIP_OBJECT_HH__
#define __ZIP_OBJECT_HH__

#include "base/types.hh"
#include "mem/port.hh"
#include "sim/clocked_object.hh"
#include "params/ZipObject.hh"
#include "mem/packet.hh"
#include "mem/request.hh"
#include "sim/system.hh"
#include "sim/eventq.hh"

#include <deque>
#include <string>
#include <cassert>

namespace gem5 {

class ZipObject : public ClockedObject
{
  private:
    /** -------------------- 输入端口类（从端） -------------------- */
    class InputPort : public ResponsePort
    {
      private:
        ZipObject* owner;
        std::string id;
        bool needToSendRetry = false;
        PacketPtr blockedPacket = nullptr;

        // === 异步响应支持 ===
        std::deque<PacketPtr> pendingResponses;
        EventFunctionWrapper sendRespEvent;
        void processSendRespEvent();

      public:
        InputPort(ZipObject* owner, const std::string& name, const std::string& id);

        bool needRetry() const { return needToSendRetry; }
        bool blocked() const { return blockedPacket != nullptr; }
        void clearRetry() { needToSendRetry = false; }

        void sendPacket(PacketPtr pkt);
        bool recvTimingReq(PacketPtr pkt) override;
        Tick recvAtomic(PacketPtr pkt) override;
        void recvFunctional(PacketPtr pkt) override;
        void recvRespRetry() override;
        AddrRangeList getAddrRanges() const override;

        const std::string& portId() const { return id; }
    };

    /** -------------------- 输出端口类（主端） -------------------- */
    class OutputPort : public RequestPort
    {
      private:
        ZipObject* owner;
        bool needToSendRetry = false;
        PacketPtr blockedPacket = nullptr;

      public:
        OutputPort(ZipObject* owner, const std::string& name)
            : RequestPort(name), owner(owner) {}

        bool needRetry() const { return needToSendRetry; }
        bool blocked() const { return blockedPacket != nullptr; }
        void clearRetry() { needToSendRetry = false; }
        void sendPacket(PacketPtr pkt);

        bool recvTimingResp(PacketPtr pkt) override;
        void recvReqRetry() override;
        void recvRangeChange() override {}
    };

    /** -------------------- 简单带就绪时间的队列 -------------------- */
    template <typename T>
    class TimedQueue {
      private:
        struct Entry { T item; Tick ready; };
        std::deque<Entry> q;

      public:
        bool push(const T& item, Tick ready) { q.push_back({item, ready}); return true; }
        bool pop() { if (!q.empty()) { q.pop_front(); return true; } return false; }
        T& front() { assert(!q.empty()); return q.front().item; }
        const T& front() const { assert(!q.empty()); return q.front().item; }
        bool empty() const { return q.empty(); }
        size_t size() const { return q.size(); }
        Tick firstReadyTime() const { assert(!q.empty()); return q.front().ready; }
        bool hasReady(Tick now) const { return !q.empty() && q.front().ready <= now; }
    };

    /** 输入任务项 */
    struct TaskItem {
        Addr offset;
        std::vector<uint8_t> data;  // 动态数据存储，支持任意大小
        
        TaskItem(Addr off, const uint8_t* src, size_t size) 
            : offset(off), data(src, src + size) {}
            
        // 获取数据大小的便捷方法
        size_t size() const { return data.size(); }
    };

    // 端口
    InputPort inputPortA;
    InputPort inputPortB;
    OutputPort outputPort;

    
    // 缓冲
    const int inputBufferEntries;
    TimedQueue<TaskItem> inputBuffer;
    
    const int outputBufferEntries;
    TimedQueue<PacketPtr> outputBuffer;

    // 事件系统
    EventFunctionWrapper nextInputEvent;
    EventFunctionWrapper nextOutputEvent;
    EventFunctionWrapper nextReqRetryEvent;

    void processNextInputEvent();
    void processNextOutputEvent();
    void processNextReqRetryEvent();

    void scheduleNextInputEvent(Tick when);
    void scheduleNextOutputEvent(Tick when);
    void scheduleNextReqRetryEvent(Tick when);

    // 参数配置
    const Cycles inputLatency;
    const Cycles outputLatency;
    const Cycles responseLatency;
    const Addr resultAddr;

    const uint64_t  dataUnitSize;

    RequestorID dmaRequestorId;
    System* system;

    AddrRangeList rangeA;
    AddrRangeList rangeB;

    Tick align(Tick when);
    //new add//
    bool validateDataSize(unsigned size) const;

  public:
    ZipObject(const ZipObjectParams &p);
    void init() override;
    Port& getPort(const std::string &if_name, PortID idx=InvalidPortID) override;

    bool recvTimingReqA(PacketPtr pkt);
    bool recvTimingReqB(PacketPtr pkt);
    bool recvTimingResp(PacketPtr pkt);

    Tick recvAtomic(PacketPtr pkt);
    void recvFunctional(PacketPtr pkt);
};

} // namespace gem5

#endif // __ZIP_OBJECT_HH__
