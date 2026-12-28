/*
  Wavedeck MilkDrop 3 engine - FFT.
  Ported from vis_milk2/fft.cpp of the MilkDrop 3 sources.
  Copyright 2005-2013 Nullsoft, Inc. BSD 3-clause licence (see LICENSE).
*/
#include <cmath>
#include <cstring>
#include "fft.h"

#define PI 3.141592653589793238462643383279502884197169399f
#define SafeDeleteArray(x) { if (x) { delete [] x; x = 0; } }

namespace md3 {

FFT::FFT() {}
FFT::~FFT() { CleanUp(); }

void FFT::Init(int samples_in, int samples_out, int bEqualize, float envelope_power)
{
    CleanUp();
    m_samples_in = samples_in;
    NFREQ = samples_out*2;
    InitBitRevTable();
    InitCosSinTable();
    if (envelope_power > 0)
        InitEnvelopeTable(envelope_power);
    if (bEqualize)
        InitEqualizeTable();
    temp1 = new float[NFREQ];
    temp2 = new float[NFREQ];
}

void FFT::CleanUp()
{
    SafeDeleteArray(envelope);
    SafeDeleteArray(equalize);
    SafeDeleteArray(bitrevtable);
    SafeDeleteArray(cossintable);
    SafeDeleteArray(temp1);
    SafeDeleteArray(temp2);
}

void FFT::InitEqualizeTable()
{
    float scaling = -0.02f;
    float inv_half_nfreq = 1.0f/(float)(NFREQ/2);
    equalize = new float[NFREQ/2];
    for (int i=0; i<NFREQ/2; i++)
        equalize[i] = scaling * logf( (float)(NFREQ/2-i)*inv_half_nfreq );
}

void FFT::InitEnvelopeTable(float power)
{
    float mult = 1.0f/(float)m_samples_in * 6.2831853f;
    envelope = new float[m_samples_in];
    if (power==1.0f)
        for (int i=0; i<m_samples_in; i++)
            envelope[i] = 0.5f + 0.5f*sinf(i*mult - 1.5707963268f);
    else
        for (int i=0; i<m_samples_in; i++)
            envelope[i] = powf(0.5f + 0.5f*sinf(i*mult - 1.5707963268f), power);
}

void FFT::InitBitRevTable()
{
    int i,j,m,temp;
    bitrevtable = new int[NFREQ];
    for (i=0; i<NFREQ; i++)
        bitrevtable[i] = i;
    for (i=0,j=0; i < NFREQ; i++)
    {
        if (j > i)
        {
            temp = bitrevtable[i];
            bitrevtable[i] = bitrevtable[j];
            bitrevtable[j] = temp;
        }
        m = NFREQ >> 1;
        while (m >= 1 && j >= m)
        {
            j -= m;
            m >>= 1;
        }
        j += m;
    }
}

void FFT::InitCosSinTable()
{
    int i,dftsize,tabsize;
    float theta;
    dftsize = 2;
    tabsize = 0;
    while (dftsize <= NFREQ) { tabsize++; dftsize <<= 1; }
    cossintable = new float[tabsize][2];
    dftsize = 2;
    i = 0;
    while (dftsize <= NFREQ)
    {
        theta = (float)(-2.0f*PI/(float)dftsize);
        cossintable[i][0] = (float)cosf(theta);
        cossintable[i][1] = (float)sinf(theta);
        i++;
        dftsize <<= 1;
    }
}

void FFT::time_to_frequency_domain(float *in_wavedata, float *out_spectraldata)
{
    int j, m, i, dftsize, hdftsize, t;
    float wr, wi, wpi, wpr, wtemp, tempr, tempi;

    if (!bitrevtable || !temp1 || !temp2 || !cossintable) return;

    // 1. set up input to the fft
    for (i=0; i<NFREQ; i++)
    {
        int idx = bitrevtable[i];
        if (idx < m_samples_in)
            temp1[i] = envelope ? in_wavedata[idx] * envelope[idx] : in_wavedata[idx];
        else
            temp1[i] = 0;
    }
    memset(temp2, 0, sizeof(float)*NFREQ);

    // 2. perform FFT
    float *real = temp1;
    float *imag = temp2;
    dftsize = 2;
    t = 0;
    while (dftsize <= NFREQ)
    {
        wpr = cossintable[t][0];
        wpi = cossintable[t][1];
        wr = 1.0f;
        wi = 0.0f;
        hdftsize = dftsize >> 1;
        for (m = 0; m < hdftsize; m+=1)
        {
            for (i = m; i < NFREQ; i+=dftsize)
            {
                j = i + hdftsize;
                tempr = wr*real[j] - wi*imag[j];
                tempi = wr*imag[j] + wi*real[j];
                real[j] = real[i] - tempr;
                imag[j] = imag[i] - tempi;
                real[i] += tempr;
                imag[i] += tempi;
            }
            wr = (wtemp=wr)*wpr - wi*wpi;
            wi = wi*wpr + wtemp*wpi;
        }
        dftsize <<= 1;
        t++;
    }

    // 3. take the magnitude & equalize it (on a log10 scale) for output
    if (equalize)
        for (i=0; i<NFREQ/2; i++)
            out_spectraldata[i] = equalize[i] * sqrtf(temp1[i]*temp1[i] + temp2[i]*temp2[i]);
    else
        for (i=0; i<NFREQ/2; i++)
            out_spectraldata[i] = sqrtf(temp1[i]*temp1[i] + temp2[i]*temp2[i]);
}

} // namespace md3
