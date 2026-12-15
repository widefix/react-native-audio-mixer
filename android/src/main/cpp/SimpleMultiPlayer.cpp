/*
 * Copyright 2019 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 * 
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <android/log.h>

// parselib includes
#include "wav/WavStreamReader.h"

// local includes
#include "SimpleMultiPlayer.h"

#include "fstream"
#include "stream/FileInputStream.h"
#include <fcntl.h>


static const char* TAG = "SimpleMultiPlayer";

using namespace oboe;
using namespace parselib;

namespace iolib {

    constexpr int32_t kMinBufferSizeInBursts = 2;
    constexpr int32_t kMinBufferMillis = 20;

    SimpleMultiPlayer::SimpleMultiPlayer()
            : mChannelCount(0), mOutputReset(false), mSampleRate(0), mNumSampleSources(0), position(0), isPlaying(false)
    {}

    DataCallbackResult SimpleMultiPlayer::MyDataCallback::onAudioReady(AudioStream *oboeStream,
                                                                       void *audioData,
                                                                       int32_t numFrames) {
        StreamState streamState = oboeStream->getState();
        if (streamState != StreamState::Open && streamState != StreamState::Started) {
            __android_log_print(ANDROID_LOG_ERROR, TAG, "  streamState:%d", streamState);
        }
        if (streamState == StreamState::Disconnected) {
            __android_log_print(ANDROID_LOG_ERROR, TAG, "  streamState::Disconnected");
        }

        memset(audioData, 0, static_cast<size_t>(numFrames) * static_cast<size_t>(mParent->mChannelCount) * sizeof(float));

        // Seeks land here, between buffers, so no track moves while it is being mixed.
        const float seek = mParent->mPendingSeek.exchange(kNoSeek);
        if (seek != kNoSeek) {
            mParent->applyPosition(seek);
        }

        if (!mParent->isPlaying) {
            return DataCallbackResult::Continue;
        }

        for(int32_t index = 0; index < mParent->mNumSampleSources; index++) {
            if (mParent->mSampleSources[index]->isPlaying()) {
                mParent->mSampleSources[index]->mixAudio(
                    (float*)audioData,
                    mParent->mChannelCount,
                    numFrames
                );
            }
        }

        mParent->mLimiter.process(static_cast<float*>(audioData), static_cast<uint32_t>(numFrames),
                                  static_cast<uint32_t>(mParent->mChannelCount));

        return DataCallbackResult::Continue;
    }

    void SimpleMultiPlayer::MyErrorCallback::onErrorAfterClose(AudioStream *oboeStream, Result error) {
        __android_log_print(ANDROID_LOG_INFO, TAG, "==== onErrorAfterClose() error:%d", error);

        mParent->stopAllSources();
        if (mParent->openStream() && mParent->startStream()) {
            mParent->mOutputReset = true;
        }
    }

    void SimpleMultiPlayer::setPosition(float position) {
        // The audio callback applies it before it mixes the next buffer. While paused, that is
        // the first buffer after resume.
        mPendingSeek.store(position);
    }

    float SimpleMultiPlayer::getPosition() {
        const float pending = mPendingSeek.load();
        if (pending != kNoSeek) return pending;
        return mNumSampleSources > 0 ? mSampleSources[0]->getPosition() : 0;
    }

    void SimpleMultiPlayer::applyPosition(float position) {
        this->position = position;
        for(int32_t index = 0; index < mNumSampleSources; index++) {
            mSampleSources[index]->setPosition(position);
        }
        mLimiter.reset();
    }

    bool SimpleMultiPlayer::openStream() {
        __android_log_print(ANDROID_LOG_INFO, TAG, "openStream()");

        // Use shared_ptr to prevent use of a deleted callback.
        mDataCallback = std::make_shared<MyDataCallback>(this);
        mErrorCallback = std::make_shared<MyErrorCallback>(this);

        // Create an audio stream
        AudioStreamBuilder builder;
        builder.setDirection(Direction::Output);
        builder.setChannelCount(mChannelCount);
        builder.setFormat(AudioFormat::Float);
        // Tracks are converted to 48 kHz WAV files before they are loaded. Keep
        // the callback at that rate and let Oboe resample for the output device.
        builder.setSampleRate(48000);
        builder.setDataCallback(mDataCallback);
        builder.setErrorCallback(mErrorCallback);
        builder.setPerformanceMode(PerformanceMode::LowLatency);
        builder.setSharingMode(SharingMode::Exclusive);
        builder.setSampleRateConversionQuality(SampleRateConversionQuality::Medium);

        Result result = builder.openStream(mAudioStream);
        if (result != Result::OK){
            __android_log_print(
                    ANDROID_LOG_ERROR,
                    TAG,
                    "openStream failed. Error: %s", convertToText(result));
            return false;
        }

        // A whole number of bursts, at least kMinBufferMillis. Oboe caps it at the stream's capacity.
        // Note: this will fail with ErrorUnimplemented if we are using a callback with OpenSL ES
        // See oboe::AudioStreamBuffered::setBufferSizeInFrames
        const int32_t burst = std::max(1, mAudioStream->getFramesPerBurst());
        const int32_t minFrames = mAudioStream->getSampleRate() * kMinBufferMillis / 1000;
        const int32_t bursts = std::max(kMinBufferSizeInBursts, (minFrames + burst - 1) / burst);
        auto bufferSize = mAudioStream->setBufferSizeInFrames(burst * bursts);
        if (bufferSize) {
            __android_log_print(
                    ANDROID_LOG_INFO,
                    TAG,
                    "buffer %d frames (burst %d, capacity %d)",
                    bufferSize.value(), burst, mAudioStream->getBufferCapacityInFrames());
        } else {
            __android_log_print(
                    ANDROID_LOG_WARN,
                    TAG,
                    "setBufferSizeInFrames failed. Error: %s", convertToText(bufferSize.error()));
        }

        mSampleRate = mAudioStream->getSampleRate();
        // No callback runs yet, so the limiter's settings can change here.
        mLimiter.setSampleRate(static_cast<float>(mSampleRate));
        mLimiter.reset();

        return true;
    }

    bool SimpleMultiPlayer::startStream() {
        int tryCount = 0;
        while (tryCount < 3) {
            bool wasOpenSuccessful = true;
            // Assume that apenStream() was called successfully before startStream() call.
            if (tryCount > 0) {
                usleep(20 * 1000); // Sleep between tries to give the system time to settle.
                wasOpenSuccessful = openStream(); // Try to open the stream again after the first try.
            }
            if (wasOpenSuccessful) {
                Result result = mAudioStream->requestStart();
                if (result != Result::OK){
                    __android_log_print(
                            ANDROID_LOG_ERROR,
                            TAG,
                            "requestStart failed. Error: %s", convertToText(result));
                    mAudioStream->close();
                    mAudioStream.reset();
                } else {
                    return true;
                }
            }
            tryCount++;
        }

        return false;
    }

    void SimpleMultiPlayer::setupAudioStream(int32_t channelCount) {
        __android_log_print(ANDROID_LOG_INFO, TAG, "setupAudioStream()");
        mChannelCount = channelCount;
        openStream();
    }

void SimpleMultiPlayer::teardownAudioStream() {
    __android_log_print(ANDROID_LOG_INFO, TAG, "teardownAudioStream()");
    // tear down the player
    if (mAudioStream) {
        mAudioStream->stop();
        mAudioStream->close();
        mAudioStream.reset();
    }
}

void SimpleMultiPlayer::addSampleSource(SampleSource* source) {
    mSampleSources.push_back(source);
    mNumSampleSources++;
}

void SimpleMultiPlayer::unloadSampleData() {
    __android_log_print(ANDROID_LOG_INFO, TAG, "unloadSampleData()");
    stopAllSources();

    for (int32_t i = 0; i < mNumSampleSources; i++) {
        delete mSampleSources[i];
    }

    mSampleSources.clear();

    mNumSampleSources = 0;
}

void SimpleMultiPlayer::pause() {
    isPlaying = false;
    mAudioStream->pause();
}

void SimpleMultiPlayer::resume() {
    isPlaying = true;
    mAudioStream->start();
}

void SimpleMultiPlayer::stopAllSources() {
    for (int32_t i = 0; i < mNumSampleSources; i++) {
        mSampleSources[i]->setStopMode();
        mSampleSources[i]->setPosition(0);
    }
    mPendingSeek.store(kNoSeek);
    mLimiter.reset();
}

void SimpleMultiPlayer::startAllSources() {
    for (int32_t i = 0; i < mNumSampleSources; i++) {
        mSampleSources[i]->setPlayMode();
        mSampleSources[i]->setPosition(0);
    }
    mPendingSeek.store(kNoSeek);
    mLimiter.reset();
}

void SimpleMultiPlayer::setPan(int index, float pan) {
    mSampleSources[index]->setPan(pan);
}

float SimpleMultiPlayer::getPan(int index) {
    return mSampleSources[index]->getPan();
}

void SimpleMultiPlayer::setGain(int index, float gain) {
    mSampleSources[index]->setGain(gain);
}

float SimpleMultiPlayer::getGain(int index) {
    return mSampleSources[index]->getGain();
}

}
