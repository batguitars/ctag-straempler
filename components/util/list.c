#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "list.h"
#include "esp_heap_caps.h"

/* PSRAM first: a card can hold hundreds of sounds, and the internal RAM is short */
#define EXT_THEN_INT 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT

void *ext_realloc(void *p, size_t size)
{
  return heap_caps_realloc_prefer(p, size, EXT_THEN_INT);
}

char *ext_strdup(const char *s)
{
  const size_t n = strlen(s) + 1;
  char *d = heap_caps_malloc_prefer(n, EXT_THEN_INT);
  if (d != NULL) memcpy(d, s, n);
  return d;
}

/* Naive linked list implementation. A list that could not be made (NULL) is an empty one to
   list_add_element, list_get_item and list_free; list_add_element takes no element without
   memory for it (NULL: the caller keeps the value). */

list_t *
list_create()
{
  list_t *l = (list_t *) heap_caps_malloc_prefer(sizeof(list_t), EXT_THEN_INT);
  if (l == NULL) return NULL;
  l->count = 0;
  l->head = NULL;
  l->tail = NULL;
  pthread_mutex_init(&(l->mutex), NULL);
  return l;
}

void
list_free(l)
  list_t  *l;
{
  list_item_t *li, *tmp;

  if (l == NULL) return;
  pthread_mutex_lock(&(l->mutex));

  li = l->head;
  while (li != NULL) {
    tmp = li->next;
    free(li->value);   // every item owns its value, not just the head
    free(li);
    li = tmp;
  }

  pthread_mutex_unlock(&(l->mutex));
  pthread_mutex_destroy(&(l->mutex));
  free(l);
  l = NULL;
}

list_item_t *
list_add_element(l, ptr)
  list_t *l;
  void *ptr;
{
  list_item_t *li;

  if (l == NULL || ptr == NULL) return NULL;
  li = (list_item_t *) heap_caps_malloc_prefer(sizeof(list_item_t), EXT_THEN_INT);
  if (li == NULL) return NULL;
  pthread_mutex_lock(&(l->mutex));

  li->value = ptr;
  li->next = NULL;
  li->prev = l->tail;

  if (l->tail == NULL) {
    l->head = l->tail = li;
  }
  else {
    l->tail->next = li;
    l->tail = li;
  }
  l->count++;

  pthread_mutex_unlock(&(l->mutex));

  return li;
}


list_item_t *
list_get_item(l, item)
  list_t *l;
  int item;
{
  list_item_t *li;
  if (l == NULL) return NULL;
  pthread_mutex_lock(&(l->mutex));

  li = l->head;
  for(int i=0;i<item && li != NULL;i++){
    li = li->next;
  }
  pthread_mutex_unlock(&(l->mutex));
  return li;
}

int
list_remove_element(l, ptr)
  list_t *l;
  void *ptr;
{
  int result = 0;
  list_item_t *li;

  pthread_mutex_lock(&(l->mutex));
  li = l->head;

  while (li != NULL) {
    if (li->value == ptr) {
      if (li->prev == NULL) {
        l->head = li->next;
      }
      else {
        li->prev->next = li->next;
      }

      if (li->next == NULL) {
        l->tail = li->prev;
      }
      else {
        li->next->prev = li->prev;
      }
      l->count--;
      // remove value
      free(li->value);
      free(li);
      result = 1;
      break;
    }
    li = li->next;
  }

  pthread_mutex_unlock(&(l->mutex));

  return result;
}

int
list_each_element(l, func)
  list_t *l;
  int (*func)(list_item_t *);
{
  list_item_t *li;
  int r = 0;
  pthread_mutex_lock(&(l->mutex));

  li = l->head;
  while (li != NULL) {
    r = func(li);
    if (r != 0) {
      break;
    }
    li = li->next;
  }
  pthread_mutex_unlock(&(l->mutex));
  return r;
}

int
list_find_element(l, el, func)
  list_t *l;
  void* el;
  int (*func)(list_item_t *, void *);
{
  list_item_t *li;
  int r = 0, cnt = 0;
  pthread_mutex_lock(&(l->mutex));

  li = l->head;
  while (li != NULL) {
    r = func(li, el);
    if (r == 0) {
      break;
    }
    li = li->next;
    cnt++;
  }
  pthread_mutex_unlock(&(l->mutex));
  if(r != 0) cnt = -1;
  return cnt;
}


list_item_t *
list_add_element_if(l, func, ptr)
  list_t *l;
  int (*func)(list_item_t *, void*); // functor, item is added if returns 0
  void *ptr;
{
  list_item_t *li;
  int r = 0;
  pthread_mutex_lock(&(l->mutex));

  li = l->head;
  while (li != NULL) {
    r = func(li, ptr);
    if (r != 0) {
      break;
    }
    li = li->next;
  }
  pthread_mutex_unlock(&(l->mutex));

  if(r == 0){
    return list_add_element(l, ptr);
  }
  return NULL;
}

// functor for string comparison
int f_compare_strings(list_item_t *item, void* value){
  char *s1 = (char*)value;
  char *s2 = (char*)item->value;
  if(s1 == NULL || s2 == NULL) return -1;
  return strcasecmp(s1, s2);  // file names: FAT ignores case
}