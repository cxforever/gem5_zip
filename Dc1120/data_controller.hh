#ifndef __ZIP_JIANMO_DC_DATA_CONTROLLER_HH__
#define __ZIP_JIANMO_DC_DATA_CONTROLLER_HH__

#include "mem/port.hh"
#include "params/DataController.hh"
#include "sim/clocked_object.hh"
#include <deque>
#include <vector>

namespace gem5
{

class DataController : public ClockedObject
{
  private:
    /** -------------------- 输入端口类（从端，CPU -> DC） -------------------- */
    class InputPort : public ResponsePort
    {
      private:
        DataController* owner;
        bool needToSendRetry = false;
        PacketPtr blockedPacket = nullptr;
        
        // 添加响应包管理
        std::deque<PacketPtr> pendingResponses;
        EventFunctionWrapper sendRespEvent;
        void processSendRespEvent();

      public:
        InputPort(DataController* owner, const std::string& name);

        bool needRetry() const { return needToSendRetry; }
        bool blocked() const { return blockedPacket != nullptr; }
        void clearRetry() { needToSendRetry = false; }

        bool recvTimingReq(PacketPtr pkt) override;
        Tick recvAtomic(PacketPtr pkt) override;
        void recvFunctional(PacketPtr pkt) override;
        void recvRespRetry() override;
        AddrRangeList getAddrRanges() const override;
    };

    /** -------------------- 输出端口类（主端，DC -> Zip） -------------------- */
    class OutputPort : public RequestPort
    {
      private:
        DataController* owner;
        bool needToSendRetry = false;
        PacketPtr blockedPacket = nullptr;

      public:
        OutputPort(DataController* owner, const std::string& name)
            : RequestPort(name), owner(owner) {}

        bool needRetry() const { return needToSendRetry; }
        bool blocked() const { return blockedPacket != nullptr; }
        void clearRetry() { needToSendRetry = false; }
        void sendPacket(PacketPtr pkt);

        bool recvTimingResp(PacketPtr pkt) override;
        void recvReqRetry() override;
    };

    /** -------------------- 输入侧任务条目（按 ZipObject 风格） -------------------- */
    struct TaskItem {
        Addr addr;
        std::vector<uint8_t> data;
    };

    /** -------------------- 带容量限制的定时队列 -------------------- */
    template <typename T>
    class TimedQueue {
      private:
        struct Entry { T item; Tick ready; };
        std::deque<Entry> q;
        size_t maxSize;

      public:
        TimedQueue(size_t size) : maxSize(size) {}
        
        bool push(const T& item, Tick ready) { 
            if (q.size() >= maxSize) return false;
            q.push_back({item, ready}); 
            return true; 
        }
        
        bool pop() { 
            if (!q.empty()) { 
                q.pop_front(); 
                return true; 
            } 
            return false; 
        }
        
        T& front() { return q.front().item; }
        const T& front() const { return q.front().item; }
        bool empty() const { return q.empty(); }
        bool full() const { return q.size() >= maxSize; }
        size_t size() const { return q.size(); }
        size_t capacity() const { return maxSize; }
        Tick firstReadyTime() const { return empty() ? MaxTick : q.front().ready; }
        bool hasReady(Tick now) const { return !empty() && q.front().ready <= now; }
    };

    // 端口
    InputPort inputPort;
    OutputPort outputPortA;
    OutputPort outputPortB;

    // 事件系统
    EventFunctionWrapper nextInputEvent;
    EventFunctionWrapper nextOutputEvent;
    EventFunctionWrapper nextRetryEvent;

    // 缓冲：
    //   - 输入缓冲存 TaskItem（数据副本）
    //   - 输出缓冲存 PacketPtr（发往 ZipObject）
    TimedQueue<TaskItem>   inputBuffer;
    TimedQueue<PacketPtr>  outputBufferA;
    TimedQueue<PacketPtr>  outputBufferB;

    // 参数配置
    const Cycles inputLatency;
    const Cycles outputLatency;
    const AddrRange addrRange;
    const uint64_t packetDataSize;

    // 事件处理方法
    void processNextInputEvent();
    void processNextOutputEvent();
    void processNextRetryEvent();

    // 事件调度方法
    void scheduleNextInputEvent(Tick when);
    void scheduleNextOutputEvent(Tick when);
    void scheduleNextRetryEvent(Tick when);

    // 辅助函数
    PacketPtr createPacketCopy(PacketPtr src);
    void safeDeletePacket(PacketPtr pkt);

  public:
    DataController(const DataControllerParams &p);
    void init() override;
    Port& getPort(const std::string &if_name, PortID idx=InvalidPortID) override;
    
    uint64_t getPacketDataSize() const { return packetDataSize; }
};

} // namespace gem5
#endif // __ZIP_JIANMO_DC_DATA_CONTROLLER_HH__