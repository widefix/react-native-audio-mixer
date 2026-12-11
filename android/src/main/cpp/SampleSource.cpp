/*
 * Copyright (C) 2020 The Android Open Source Project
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

#include <math.h>
#include <algorithm>
#include <cmath>
#include "SampleSource.h"

static const float MIN_DB = -40;

namespace iolib {

    SampleSource::SampleSource(const char* fileName, float pan)
            :
              mFileName(fileName),
              mFileDescriptor(open(fileName, O_RDONLY)),
              mStream(parselib::FileInputStream(mFileDescriptor)),  // Initialize mStream with the file descriptor
              mReader(parselib::WavStreamReader(&mStream)),  // Initialize the reader with the stream
              mCurSampleIndex(0),
              mIsPlaying(false),
              mGain(1.0f)
    {
        mReader.parse();
        setPan(pan);

        auto total = mReader.getNumSampleFrames();

        float minDecibels = 0;
        float maxDecibels = MIN_DB;

        // We'll take average for a chunk since that is a good practical approximation
        int chunkSize = 2048;
        float* buffer = new float[2048];
        for (int i = 0; i < total; i+=chunkSize) {
            // Skipping last chunk to avoid dealing with end-of-data bounds
            if ((total - i) < chunkSize)
                continue;

            // Calculate average amplitude for the chunk
            float minAmplitude = 1;
            float maxAmplitude = 0;
            mReader.getDataFloat(buffer, 2048 / mReader.getNumChannels());
            for (int j = 0; j < chunkSize; j++) {
                float f = buffer[j];
                if (f < 0) f *= -1;

                if (f > maxAmplitude)
                    maxAmplitude = f;

                if (f < minAmplitude)
                    minAmplitude = f;
            }

            float tmpMinDecibels;
            if (minAmplitude == 0)
                tmpMinDecibels = MIN_DB;
            else tmpMinDecibels = fmax(MIN_DB, log10(minAmplitude) * (float)10);
            if (tmpMinDecibels < minDecibels)
                minDecibels = tmpMinDecibels;

            float tmpMaxDecibels = log10(maxAmplitude) * (float)10;
            if (tmpMaxDecibels > maxDecibels)
                maxDecibels = tmpMaxDecibels;
        }

        delete[] buffer;
        mMinDecibels = minDecibels;
        mMaxDecibels = maxDecibels;
    }

    void SampleSource::mixAudio(float* outBuff, int numChannels, int32_t numFrames) {
        int32_t sampleChannels = mReader.getNumChannels();
        int32_t numSamples = mReader.getNumSampleFrames() * sampleChannels;
        int32_t samplesLeft = numSamples - mCurSampleIndex;
        int32_t numWriteFrames = mIsPlaying && sampleChannels >= 1 && sampleChannels <= kMaxSampleChannels
                                 ? std::min(numFrames, samplesLeft / sampleChannels)
                                 : 0;

        float amplitudeMax = 0;

        // The audio callback must not allocate, so read through one fixed buffer in chunks.
        for (int32_t done = 0; done < numWriteFrames;) {
            int32_t chunkFrames = std::min(numWriteFrames - done, kMixChunkFrames);
            mReader.getDataFloat(mMixBuffer, chunkFrames);
            float* out = outBuff + done * numChannels;

            for (int32_t frame = 0; frame < chunkFrames; frame++) {
                if (sampleChannels == 1) {
                    float sample = mMixBuffer[frame];
                    amplitudeMax = std::max(amplitudeMax, std::fabs(sample));
                    if (numChannels == 1) {
                        out[frame] += sample * mGain;
                    } else {
                        out[frame * 2] += sample * mLeftGain;
                        out[frame * 2 + 1] += sample * mRightGain;
                    }
                } else {
                    float left = mMixBuffer[frame * 2];
                    float right = mMixBuffer[frame * 2 + 1];
                    amplitudeMax = std::max(amplitudeMax, std::max(std::fabs(left), std::fabs(right)));
                    if (numChannels == 1) {
                        out[frame] += left * mLeftGain + right * mRightGain;
                    } else {
                        out[frame * 2] += left * mLeftGain;
                        out[frame * 2 + 1] += right * mRightGain;
                    }
                }
            }
            mCurSampleIndex += chunkFrames * sampleChannels;
            done += chunkFrames;
        }

        float logPower = fmax((float)MIN_DB, log10(amplitudeMax) * (float)10);
        float scaledPower = fmin((float)1, (logPower - mMinDecibels) / (mMaxDecibels - mMinDecibels));
        mLastAmplitude = scaledPower * mGain;

        // silence
        // no need as the output buffer would need to have been filled with silence
        // to be mixed into
    }

    float SampleSource::getPosition() {
        auto current = static_cast<float>(mCurSampleIndex);
        auto total = static_cast<float>(mReader.getNumSampleFrames() * mReader.getNumChannels());

        return current / total;
    }

    void SampleSource::setPosition(float position) {
        auto total = static_cast<float>(mReader.getNumSampleFrames() * mReader.getNumChannels());
        auto newPosition = static_cast<int>(position * total);
        if (newPosition % 2 == 1)
            newPosition--;

        mCurSampleIndex = newPosition;
        mReader.setDataPosition(mCurSampleIndex / mReader.getNumChannels());
    }

    float SampleSource::getAmplitude() {
        return mLastAmplitude;
    }

}