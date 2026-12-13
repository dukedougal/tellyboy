/* <tellyboy/port/storage.h> -- WHAT THE STORAGE CAPABILITY ASKS OF A PORT.
 *
 * The capacity, and a read. Both from the main program. The port brings its chip up on the first call and
 * answers 0 for the size if it does not respond; the capability checks every range against that size before
 * it asks for a read, so the port's read is never given one past the end.
 *
 * WRITING: the erase unit (0: read only), an erase of one unit, and a write. The capability checks every range and
 * every alignment before it asks, so the port is given only whole, in-range units. A read-only port answers all three
 * with TB_PORT_STORAGE_READ_ONLY(), below.
 *
 * Only a build that links components/storage asks: no weak default, as with every port hook. */
#ifndef TB_PORT_STORAGE_H
#define TB_PORT_STORAGE_H

unsigned long tb_port_storage_size(void);
void          tb_port_storage_read(unsigned long offset, void *buffer, unsigned length);
unsigned long tb_port_storage_erase_unit(void);
int           tb_port_storage_erase(unsigned long offset);                       /* one unit: 0, or negative if it did not take */
void          tb_port_storage_write(unsigned long offset, const void *data, unsigned length);

/* A READ-ONLY PORT, said in one line: no erase unit, so the capability never calls the other two */
#define TB_PORT_STORAGE_READ_ONLY() \
    unsigned long tb_port_storage_erase_unit(void) { return 0ul; } \
    int tb_port_storage_erase(unsigned long offset) { (void)offset; return -1; } \
    void tb_port_storage_write(unsigned long offset, const void *data, unsigned length) { (void)offset; (void)data; (void)length; }

#endif /* TB_PORT_STORAGE_H */
