---------------------------------------------------------------------------
-- (c) 2013 mark watson
-- I am happy for anyone to use this for non-commercial use.
-- If my vhdl files are used commercially or otherwise sold,
-- please contact me for explicit permission at scrameta (gmail).
-- This applies for source and binary form and derived works.
---------------------------------------------------------------------------
LIBRARY ieee;
USE ieee.std_logic_1164.all;
USE ieee.numeric_std.all;

ENTITY sram IS
PORT 
( 
	ADDRESS : IN STD_LOGIC_VECTOR(18 DOWNTO 0);
	DIN : IN STD_LOGIC_vector(15 downto 0);
	WREN : IN STD_LOGIC;
	
	clk : in std_logic;
	clk_fast : in std_logic; -- 4 x clk, same PLL, phase aligned (write strobe placement)
	reset_n : in std_logic;
	
	request : in std_logic;
	
	width_16bit : in std_logic;
	
	-- SRAM interface
	SRAM_ADDR: OUT STD_LOGIC_VECTOR(17 downto 0);
	SRAM_CE_N: OUT STD_LOGIC;
	SRAM_OE_N: OUT STD_LOGIC;
	SRAM_WE_N: OUT STD_LOGIC;

	SRAM_LB_N: OUT STD_LOGIC;
	SRAM_UB_N: OUT STD_LOGIC;
	
	SRAM_DQ: INOUT STD_LOGIC_VECTOR(15 downto 0);
	
	-- Provide data to system
	DOUT : OUT STD_LOGIC_VECTOR(15 downto 0);
	complete : out std_logic
);

END sram;

-- TODO, implement 32-bit accesses in two cycles

-- Timing (T = one clk cycle, ~17.6ns; clk_fast = 4 x clk from the same PLL, phase aligned).
-- See /mnt/project-files/sram/ (sram_timing.png) for the drawn version.
--
-- Latency seen by the core (complete):
--   write : posted. complete is combinational in the request cycle (as
--           internalromram does for its RAM), so the mmu can issue the next
--           access in the very next cycle. Writes can go back to back.
--   read  : complete one cycle after the request edge, as before, except a
--           read captured on the edge straight after a write waits one more
--           cycle (the write is still on the pins until E1+T/4).
--
-- A write captured at E0 runs on the pins during E0..E1:
--   address/LB/UB : registered copy, loaded at E0, through a read/write mux
--                   (~8ns to the pins at the slow corner); held until E1+T/4,
--                   or replaced at E1 by a back-to-back write's address
--   WE_N          : low E0+T/2 .. E1 (8.8ns; tPWE 8ns for -10)
--   DQ            : loaded and driven from E0+T/2, held until E1+T/2
--   OE_N          : high for the write cycle and the cycle after it
--   address setup to WE fall ~ T/2 minus the mux path (about 4ns)
--   data setup to WE rise    T/2 (8.8ns, tSD 6ns)
--   data hold after WE rise  T/2 (8.8ns)
--   address hold after WE rise: T/4 for a lone write; for back-to-back writes
--                   the mux path delay minus WE's IOE clock-to-pin (see SDC)
--
-- Reads keep the combinational address, so a read has the request cycle plus
-- the access cycle to settle (tAA 10ns).
--
-- WE_N, OE_N, DQ out and DQ output enable all come straight from registers so
-- they pack into the IOEs (FAST_OUTPUT_REGISTER / FAST_OUTPUT_ENABLE_REGISTER).
ARCHITECTURE registered_write OF sram IS
	-- clk domain
	signal write_reg : std_logic;
	signal read_reg : std_logic;
	signal read_after_write_reg : std_logic;
	signal read_late_reg : std_logic;
	signal oe_n_reg : std_logic;
	signal data_reg : std_logic_vector(15 downto 0);
	signal wr_addr_reg : std_logic_vector(17 downto 0);
	signal wr_lb_n_reg : std_logic;
	signal wr_ub_n_reg : std_logic;
	signal toggle_reg : std_logic;

	-- keep write_reg as its own register so the SDC can name it and oe_n_reg
	-- stays free to pack into the OE_N IOE.
	attribute preserve : boolean;
	attribute preserve of write_reg : signal is true;

	signal lb_n : std_logic;
	signal ub_n : std_logic;

	-- clk_fast domain
	signal reset_fast_n : std_logic;
	signal toggle_fast_reg : std_logic;
	signal first_quarter : std_logic; -- this clk_fast edge is E+T/4
	signal phase_reg : unsigned(1 downto 0);
	signal we_n_fast_reg : std_logic;
	signal dq_oe_fast_reg : std_logic;
	signal dq_out_fast_reg : std_logic_vector(15 downto 0);
	signal wr_sel_fast_reg : std_logic; -- holds the write address on the pins until E1+T/4
	signal wr_sel : std_logic;

	signal low_byte : std_logic_vector(7 downto 0);
BEGIN
	lb_n <= not(width_16bit) and address(0);
	ub_n <= not(width_16bit) and not(address(0));

	-- clk domain: capture the request
	process(clk,reset_n)
	begin
		if (reset_n = '0') then
			write_reg <= '0';
			read_reg <= '0';
			read_after_write_reg <= '0';
			read_late_reg <= '0';
			oe_n_reg <= '1';
			data_reg <= (others=>'0');
			wr_addr_reg <= (others=>'0');
			wr_lb_n_reg <= '1';
			wr_ub_n_reg <= '1';
			toggle_reg <= '0';
		elsif (clk'event and clk='1') then
			toggle_reg <= not(toggle_reg);

			write_reg <= request and wren;
			read_reg <= request and not(wren);
			read_after_write_reg <= request and not(wren) and write_reg;
			read_late_reg <= read_reg and read_after_write_reg;
			oe_n_reg <= (request and wren) or write_reg;

			if (request = '1' and wren = '1') then
				wr_addr_reg <= address(18 downto 1);
				wr_lb_n_reg <= lb_n;
				wr_ub_n_reg <= ub_n;
				if (width_16bit = '1') then
					data_reg <= din;
				else
					data_reg <= din(7 downto 0)&din(7 downto 0);
				end if;
			end if;
		end if;
	end process;

	-- clk_fast domain: place WE, the DQ drive and the address hold around the clk cycle.
	-- toggle_reg flips on every clk edge; the first clk_fast edge to see the new
	-- value is E+T/4. phase_reg counts the clk_fast edges after that one.
	first_quarter <= toggle_reg xor toggle_fast_reg;

	reset_release_fast : entity work.reset_release
		port map (clk=>clk_fast, reset_n=>reset_n, reset_n_out=>reset_fast_n);

	process(clk_fast,reset_fast_n)
	begin
		if (reset_fast_n = '0') then
			toggle_fast_reg <= '0';
			phase_reg <= (others=>'0');
			we_n_fast_reg <= '1';
			dq_oe_fast_reg <= '0';
			dq_out_fast_reg <= (others=>'0');
			wr_sel_fast_reg <= '0';
		elsif (clk_fast'event and clk_fast='1') then
			toggle_fast_reg <= toggle_reg;

			if (first_quarter = '1') then
				phase_reg <= "01";
			else
				phase_reg <= phase_reg + 1;
			end if;

			-- E+T/4: keep (or, after the last write, release) the write address on the pins.
			if (first_quarter = '1') then
				wr_sel_fast_reg <= write_reg;
			end if;

			if (phase_reg = "01") then           -- E+T/2
				we_n_fast_reg <= not(write_reg);
				dq_oe_fast_reg <= write_reg;
				if (write_reg = '1') then
					dq_out_fast_reg <= data_reg;
				end if;
			elsif (phase_reg = "11") then        -- next E
				we_n_fast_reg <= '1';
			end if;
		end if;
	end process;

	-- output
	wr_sel <= write_reg or wr_sel_fast_reg;
	SRAM_ADDR <= wr_addr_reg when wr_sel = '1' else address(18 downto 1);
	SRAM_LB_N <= wr_lb_n_reg when wr_sel = '1' else lb_n;
	SRAM_UB_N <= wr_ub_n_reg when wr_sel = '1' else ub_n;
	SRAM_CE_N <= '0';
	SRAM_OE_N <= oe_n_reg;
	SRAM_WE_N <= we_n_fast_reg;
	SRAM_DQ <= dq_out_fast_reg when dq_oe_fast_reg = '1' else (others=>'Z');

	LOW_BYTE <= SRAM_DQ(7 downto 0) when address(0)='0' else SRAM_DQ(15 downto 8);
	DOUT <= SRAM_DQ(15 downto 8)&LOW_BYTE;

	-- writes complete in the request cycle (posted); reads one cycle after the
	-- request edge, or two if they were captured straight after a write.
	complete <= (request and wren) or (read_reg and not(read_after_write_reg)) or read_late_reg;
END registered_write;

--ARCHITECTURE fast OF sram IS
--	signal we_n : std_logic;
--	signal dq : std_logic_vector(7 downto 0);
--	
--BEGIN
--	we_n <= not(clk) nand WREN;
--	dq <= SRAM_DQ(7 downto 0) when address(0)='0' else
--		SRAM_DQ(15 downto 8);
--		
--	-- output
--	SRAM_ADDR <= ADDRESS(18 downto 1);
--	--SRAM_ADDR <= ADDRESS(17 downto 0);
--	SRAM_CE_N <= '0';
--	SRAM_OE_N <= WREN;
--	SRAM_WE_N <= we_n;
--	
--	SRAM_LB_N <= ADDRESS(0);
--	SRAM_UB_N <= NOT(ADDRESS(0));
--	--SRAM_LB_N <= '0';
--	--SRAM_UB_N <= '0';
--		
--	DOUT <= dq;		
--	SRAM_DQ <= DIN&DIN when wren='1' else (others=>'Z');
--	
--	-- immediate completion
--	complete <= request;
--END fast;