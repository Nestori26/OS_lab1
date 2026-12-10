#include <pthread.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <memory>
#include <string>
#include <thread>
#include <utility>
using namespace std;
class Event {
public:
    Event(long sequence, string text, size_t buf_len)
        : sequence_(sequence),
        text_(move(text)),
        buffer_(new int[buf_len]),
        buf_len_(buf_len) {
        for (size_t i = 0; i < buf_len_; ++i)
            buffer_[i] = static_cast<int>(sequence * 1000 + static_cast<long>(i));
    }
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
    Event(Event&&) = delete;
    Event& operator=(Event&&) = delete;
    long            sequence() const { return sequence_; }
    const string& text()     const { return text_; }
    size_t          size()     const { return buf_len_; }
    const int* data()     const { return buffer_.get(); }
    long buffer_checksum() const {
        long s = 0;
        for (size_t i = 0; i < buf_len_; ++i) s += buffer_[i];
        return s;
    }
private:
    long                sequence_;
    string              text_;
    unique_ptr<int[]>   buffer_;
    size_t              buf_len_;
};
class Monitor {
public:
    Monitor() : ready_(false), stopping_(false), data_(nullptr), sequence_(0) {
        pthread_mutex_init(&mutex_, nullptr);
        pthread_cond_init(&condition_, nullptr);
        pthread_cond_init(&not_full_, nullptr); 
    }
    ~Monitor() {
        pthread_cond_destroy(&not_full_);
        pthread_cond_destroy(&condition_);
        pthread_mutex_destroy(&mutex_);
    }
    Monitor(const Monitor&) = delete;
    Monitor& operator=(const Monitor&) = delete;
    void provide(void* payload) {
        pthread_mutex_lock(&mutex_);
        while (ready_ && !stopping_)
            pthread_cond_wait(&not_full_, &mutex_); 
        if (stopping_) {
            pthread_mutex_unlock(&mutex_);
            delete static_cast<Event*>(payload);
            return;
        }
        ++sequence_;
        data_ = payload;
        ready_ = true;
        print_msg("Поставщик", "→ отправлено событие", sequence_);
        pthread_cond_signal(&condition_); 
        pthread_mutex_unlock(&mutex_);
    }
    void* consume() {
        pthread_mutex_lock(&mutex_);
        while (!ready_ && !stopping_)
            pthread_cond_wait(&condition_, &mutex_);
        if (!ready_ && stopping_) {
            pthread_mutex_unlock(&mutex_);
            return nullptr;
        }
        void* payload = data_;
        data_ = nullptr;
        ready_ = false;
        print_msg("Потребитель", "← обработано событие", sequence_);
        pthread_cond_signal(&not_full_); 
        pthread_mutex_unlock(&mutex_);
        return payload;
    }
    void stop() {
        pthread_mutex_lock(&mutex_);
        stopping_ = true;
        pthread_cond_broadcast(&condition_);
        pthread_cond_broadcast(&not_full_);
        pthread_mutex_unlock(&mutex_);
    }
private:
    pthread_mutex_t mutex_;
    pthread_cond_t  condition_;  
    pthread_cond_t  not_full_;   
    bool            ready_;
    bool            stopping_;
    void* data_;
    long            sequence_;
    static void print_msg(const char* who, const char* what, long seq) {
        timespec t{};
        clock_gettime(CLOCK_REALTIME, &t);
        tm tm_l{};
        localtime_r(&t.tv_sec, &tm_l);
        printf("[%02d:%02d:%02d] %-11s %s #%ld\n",
            tm_l.tm_hour, tm_l.tm_min, tm_l.tm_sec, who, what, seq);
        fflush(stdout);
    }
};

struct ProducerArgs {
    Monitor* monitor;
    long     count;
};
static void* producer_routine(void* arg) {
    ProducerArgs* a = static_cast<ProducerArgs*>(arg);
    for (long i = 1; i <= a->count; ++i) {
        this_thread::sleep_for(chrono::seconds(1));
        Event* e = new Event(i, "событие от поставщика", 256);
        a->monitor->provide(e);
    }
    return nullptr;
}
struct ConsumerArgs {
    Monitor* monitor;
    atomic<long>* checksum;
    long* processed;
};
static void* consumer_routine(void* arg) {
    ConsumerArgs* a = static_cast<ConsumerArgs*>(arg);
    for (;;) {
        void* p = a->monitor->consume();
        if (p == nullptr) break;
        Event* e = static_cast<Event*>(p);
        a->checksum->fetch_add(e->buffer_checksum(), memory_order_relaxed);
        ++(*a->processed);
        delete e;
    }
    return nullptr;
}
int main() {
    Monitor monitor;
    atomic<long> checksum{ 0 };
    long processed = 0;

    ProducerArgs pargs{ &monitor, 5 };
    ConsumerArgs cargs{ &monitor, &checksum, &processed };
    timespec wall_start, cpu_start;
    clock_gettime(CLOCK_MONOTONIC, &wall_start);
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu_start);
    pthread_t producer, consumer;
    pthread_create(&producer, nullptr, producer_routine, &pargs);
    pthread_create(&consumer, nullptr, consumer_routine, &cargs);
    pthread_join(producer, nullptr);
    monitor.stop();               
    pthread_join(consumer, nullptr);

    timespec wall_end, cpu_end;
    clock_gettime(CLOCK_MONOTONIC, &wall_end);
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu_end);

    auto secs = [](const timespec& a, const timespec& b) {
        return (b.tv_sec - a.tv_sec) + (b.tv_nsec - a.tv_nsec) / 1e9;
        };
    double wall = secs(wall_start, wall_end);
    double cpu = secs(cpu_start, cpu_end);

    printf("\nМонитор остановлен. Обработано событий: %ld. "
        "Контрольная сумма payload: %ld.\n",
        processed, checksum.load());
    printf("Астрономическое время работы: %.2f с; "
        "затрачено CPU процесса: %.3f с "
        "(доля CPU = %.1f%% — ожидание почти не нагружает процессор).\n",
        wall, cpu, wall > 0 ? 100.0 * cpu / wall : 0.0);
    return 0;
}
