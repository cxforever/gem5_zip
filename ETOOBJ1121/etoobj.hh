#ifndef __ETO_OBJ_HH__
#define __ETO_OBJ_HH__

#include <queue>
#include <deque>
#include <memory>
#include <vector>

#include "mem/packet.hh"
#include "mem/port.hh"
#include "base/addr_range.hh"
#include "base/types.hh"
#include "params/EtoObj.hh"
#include "sim/clocked_object.hh"
#include "sim/eventq.hh"

namespace gem5
{

class EtoObj : public ClockedObject
{
  private:
    /*------------------ 子类声明 ------------------*/
    class MultiInPort : public ResponsePort
    {
      private:
        EtoObj* owner;
        unsigned id;
        PacketPtr blockedPacket = nullptr;

      public:
        MultiInPort(EtoObj* owner, const std::string& name, unsigned id)
            : ResponsePort(name), owner(owner), id(id) {}

        bool blocked() const { return blockedPacket != nullptr; }
        void sendPacket(PacketPtr pkt);

        AddrRangeList getAddrRanges() const override;
        bool recvTimingReq(PacketPtr pkt) override;
        Tick recvAtomic(PacketPtr pkt) override;
        void recvFunctional(PacketPtr pkt) override;
        void recvRespRetry() override;
        
        unsigned getId() const { return id; }
    };

    class SingleOutPort : public RequestPort
    {
      private:
        EtoObj* owner;
        PacketPtr blockedPacket = nullptr;

      public:
        SingleOutPort(EtoObj* owner, const std::string& name)
            : RequestPort(name), owner(owner) {}

        bool blocked() const { return blockedPacket != nullptr; }
        void sendPacket(PacketPtr pkt);

        bool recvTimingResp(PacketPtr pkt) override;
        void recvReqRetry() override;
    };

    template <typename T>
    class TimedQueue
    {
      private:
        Tick latency;
        std::queue<T> items;
        std::queue<Tick> insertTimes;

      public:
        TimedQueue(Tick l = 0) : latency(l) {}

        void push(T item, Tick t) {
            items.push(item);
            insertTimes.push(t);
        }
        void pop() {
            items.pop();
            insertTimes.pop();
        }
        bool empty() const { return items.empty(); }
        T front() { return items.front(); }
        bool hasReady(Tick now) const {
            return !empty() && (now - insertTimes.front()) >= latency;
        }
        Tick firstReadyTime() const { return insertTimes.front() + latency; }
        size_t size() const { return items.size(); }
    };

    /*------------------ 成员变量 ------------------*/
    // 注意：按照声明顺序初始化
    std::vector<std::unique_ptr<MultiInPort>> multi_in_ports;
    SingleOutPort single_out_port;

    unsigned numInputs;
    std::vector<Tick> inputLatencies;
    Tick outputLatency;

    AddrRange addrRange;  // 移到 outputEvent 之前

    // 输入队列 - 每个输入端口一个队列
    std::vector<TimedQueue<PacketPtr>> inQueues;
    
    // 输出队列 - 单个队列
    TimedQueue<PacketPtr> outQueue;

    // 事件系统
    std::vector<EventFunctionWrapper> inputEvents;
    EventFunctionWrapper outputEvent;

    // 轮流发送管理
    unsigned nextInputPort;
    bool outputBlocked;

    /*------------------ 内部逻辑 ------------------*/
    void processInputEvent(unsigned idx);
    void scheduleInputEvent(unsigned idx, Tick when);
    
    void processOutputEvent();
    void scheduleOutputEvent(Tick when);

  public:
    EtoObj(const EtoObjParams &p);
    Port &getPort(const std::string &if_name, PortID idx = InvalidPortID) override;

    bool recvTimingReq(PacketPtr pkt, unsigned port);
    bool recvTimingResp(PacketPtr pkt);
    Tick recvAtomic(PacketPtr pkt, unsigned port);
    void recvFunctional(PacketPtr pkt, unsigned port);
};

} // namespace gem5

#endif // __ETO_OBJ_HH__