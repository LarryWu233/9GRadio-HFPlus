/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <android/log.h>
#include <jni.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include "rsp1_driver.h"

namespace {
JavaVM* vm;
using Clock = std::chrono::steady_clock;

class Receiver {
public:
    enum class Control { None, Tune, Gain };

    explicit Receiver(rsp1_device* device) : device(device) {}
    ~Receiver() {
        stop();
        rsp1_close(device);
    }

    bool start() {
        if (thread.joinable()) return running.load();
        stopping = false;
        started = false;
        active = true;
        try {
            thread = std::thread([this] { read(); });
        } catch (...) {
            active = false;
            return false;
        }
        std::unique_lock lock(mutex);
        changed.wait(lock, [this] { return started || !active; });
        return started && running.load();
    }

    void stop() {
        stopping = true;
        if (thread.joinable()) thread.join();
    }

    bool setRate(int rate) {
        return !thread.joinable() && rsp1_rate(device, rate) == 0;
    }

    bool request(Control control, uint32_t value) {
        if (!thread.joinable()) return apply(control, value);
        std::unique_lock lock(mutex);
        if (!active || !running) return false;
        pending = control;
        argument = value;
        changed.wait(lock, [this] { return pending == Control::None || !active; });
        return active && controlResult;
    }

    jobject owner = nullptr;
    jmethodID onIq = nullptr;
    std::atomic<bool> running{false};

private:
    bool apply(Control control, uint32_t value) {
        if (control == Control::Gain) return rsp1_gain(device, static_cast<int>(value)) == 0;
        // libusb can dispatch IQ completions inside a synchronous register write.
        settleUntil = Clock::time_point::max();
        const bool ok = rsp1_tune(device, value) == 0;
        if (ok) frequency = value;
        settleUntil = Clock::now() + std::chrono::milliseconds(20);
        return ok;
    }

    int poll() {
        if (stopping) return 0;
        Control operation;
        uint32_t value;
        {
            std::lock_guard lock(mutex);
            operation = pending;
            value = argument;
        }
        if (operation == Control::None) return 1;
        const bool ok = apply(operation, value);
        {
            std::lock_guard lock(mutex);
            controlResult = ok;
            pending = Control::None;
        }
        changed.notify_all();
        return ok && !stopping;
    }

    void read() {
        if (vm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
            int result = rsp1_read(device,
                [](const int16_t* input, int count, uint32_t lost, void* context) {
                    static_cast<Receiver*>(context)->samples(input, count, lost);
                },
                [](void* context) { return static_cast<Receiver*>(context)->poll(); },
                [](void* context) {
                    auto* r = static_cast<Receiver*>(context);
                    {
                        std::lock_guard lock(r->mutex);
                        r->running = true;
                        r->started = true;
                    }
                    r->changed.notify_all();
                }, this);
            if (result < 0) __android_log_print(ANDROID_LOG_WARN, "Rsp1", "USB stream stopped (%d)", result);
            vm->DetachCurrentThread();
        }
        {
            std::lock_guard lock(mutex);
            active = false;
            running = false;
            pending = Control::None;
        }
        changed.notify_all();
    }

    void samples(const int16_t* input, int count, uint32_t lost) {
        if (stopping || !running || Clock::now() < settleUntil) return;
        converted.resize(count);
        std::transform(input, input + count, converted.begin(), [](int16_t value) {
            return value * (1.0f / 32768.0f);
        });
        jfloatArray array = env->NewFloatArray(count);
        if (array) {
            env->SetFloatArrayRegion(array, 0, count, converted.data());
            if (!env->ExceptionCheck()) env->CallVoidMethod(owner, onIq, array,
                static_cast<jlong>(frequency), static_cast<jlong>(lost));
            env->DeleteLocalRef(array);
        }
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            stopping = true;
        }
    }

    rsp1_device* device;
    JNIEnv* env = nullptr;
    std::thread thread;
    std::atomic<bool> stopping{false};
    std::mutex mutex;
    std::condition_variable changed;
    bool started = false;
    bool active = false;
    bool controlResult = false;
    Control pending = Control::None;
    uint32_t argument = 0;
    uint32_t frequency = 10000000;
    Clock::time_point settleUntil{};
    std::vector<float> converted;
};

Receiver* receiver(jlong handle) { return reinterpret_cast<Receiver*>(handle); }
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* value, void*) {
    vm = value;
    return JNI_VERSION_1_6;
}

#define RSP1_JNI(name) Java_com_radiosport_ninegradio_source_Rsp1Source_##name

extern "C" JNIEXPORT jlong JNICALL RSP1_JNI(nativeOpen)(JNIEnv* env, jobject owner, jint fd, jboolean generic) {
    auto* device = rsp1_open(fd, generic);
    if (!device) return 0;
    auto r = std::make_unique<Receiver>(device);
    jclass type = env->GetObjectClass(owner);
    r->onIq = env->GetMethodID(type, "onIq", "([FJJ)V");
    env->DeleteLocalRef(type);
    if (!r->onIq) return 0;
    r->owner = env->NewGlobalRef(owner);
    if (!r->owner) return 0;
    return reinterpret_cast<jlong>(r.release());
}

extern "C" JNIEXPORT void JNICALL RSP1_JNI(nativeClose)(JNIEnv* env, jobject, jlong handle) {
    std::unique_ptr<Receiver> r(receiver(handle));
    r->stop();
    env->DeleteGlobalRef(r->owner);
}

extern "C" JNIEXPORT jboolean JNICALL RSP1_JNI(nativeStart)(JNIEnv*, jobject, jlong handle) {
    return receiver(handle)->start();
}

extern "C" JNIEXPORT void JNICALL RSP1_JNI(nativeStop)(JNIEnv*, jobject, jlong handle) {
    receiver(handle)->stop();
}

extern "C" JNIEXPORT jboolean JNICALL RSP1_JNI(nativeRunning)(JNIEnv*, jobject, jlong handle) {
    return receiver(handle)->running;
}

extern "C" JNIEXPORT jboolean JNICALL RSP1_JNI(nativeRate)(JNIEnv*, jobject, jlong handle, jint rate) {
    return receiver(handle)->setRate(rate);
}

extern "C" JNIEXPORT jboolean JNICALL RSP1_JNI(nativeTune)(JNIEnv*, jobject, jlong handle, jlong hz) {
    return receiver(handle)->request(Receiver::Control::Tune, static_cast<uint32_t>(hz));
}

extern "C" JNIEXPORT jboolean JNICALL RSP1_JNI(nativeGain)(JNIEnv*, jobject, jlong handle, jint gain) {
    return receiver(handle)->request(Receiver::Control::Gain, static_cast<uint32_t>(gain));
}
