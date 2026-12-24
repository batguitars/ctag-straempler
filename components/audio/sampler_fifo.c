#include "esp_attr.h"     // the per-sample reads in IRAM (the audio path)
#include "sampler_fifo.h"
#include <string.h>

void fifo_init(fifo_t* f, int32_t* buf, size_t size){
    f->head = 0;
    f->tail = 0;
    f->free_slots = f->size = size;
    f->buffer = buf;
}


IRAM_ATTR int fifo_pop_element(fifo_t* f, int32_t* sample){
    int i = 0;

    if(f->free_slots < f->size) // check if it is possible to get an element
    {
        *sample = f->buffer[f->tail++];
        f->free_slots++;
        
        if(f->tail == f->size) // check for wrap around
            f->tail = 0;
        i++;
    }
    
    return i; //number of elements read, is 0 or 1
}


int fifo_write(fifo_t* f, const int32_t* buf, int n_int_32_elements){
    const int n = n_int_32_elements < (int)f->free_slots ? n_int_32_elements : (int)f->free_slots;
    if (n <= 0) return 0;
    const int left = f->size - f->head, first = n < left ? n : left;    // up to the buffer's end, the rest from its start
    memcpy(&f->buffer[f->head], buf, first * sizeof(*buf));
    memcpy(f->buffer, buf + first, (n - first) * sizeof(*buf));
    f->head = first == left ? n - first : f->head + n;
    f->free_slots -= n;
    return n;
}


IRAM_ATTR int fifo_read_element(fifo_t* f, int32_t* sample)
{
    int i = 0;
    
    if(f->free_slots < f->size) //see if any data is available
    {
        *sample = f->buffer[f->tail];  //grab an int32_t element from the buffer
        i++;
    }
    
    return i; //number of elements read, is 0 or 1
}

IRAM_ATTR void fifo_drop_samples(fifo_t* f, int32_t num_samples)
{
    
    for(int i = 0; i < num_samples; i++)
    {
        if(f->free_slots < f->size) //see if any data is available
        {
            f->tail++;  //increment the tail
            f->free_slots++;
            if( f->tail == f->size ) //check for wrap-around
            {
                f->tail = 0;
            }
        }
    }
}

